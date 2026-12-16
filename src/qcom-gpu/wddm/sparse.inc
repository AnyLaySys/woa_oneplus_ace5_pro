static PSINGLE_LIST_ENTRY SparseBucket(A830_CLIENT *c,ULONG handle) {
    return &c->SparseBuckets[handle%RTL_NUMBER_OF(c->SparseBuckets)];
}
static A830_SPARSE *FindSparse(A830_CLIENT *c,ULONG handle) {
    for(PSINGLE_LIST_ENTRY e=SparseBucket(c,handle)->Next;e;e=e->Next) {
        A830_SPARSE *s=CONTAINING_RECORD(e,A830_SPARSE,HashEntry);
        if(s->Handle==handle && !s->Released)return s;
    }
    return NULL;
}
static VOID DropSparseRefs(A830_CLIENT *c,const ULONGLONG *pages,ULONG count) {
    for(ULONG at=0;at<count;) {
        ULONG handle=(ULONG)(pages[at]>>32),end=at+1;
        while(end<count && (ULONG)(pages[end]>>32)==handle)end++;
        if(handle)c->SparseRefs[handle-1]-=end-at;
        at=end;
    }
}
static VOID FreeSparse(A830_BRIDGE *g,A830_CLIENT *c,A830_SPARSE *s) {
    DropSparseRefs(c,s->Pages,(ULONG)(s->Size>>PAGE_SHIFT));
    PSINGLE_LIST_ENTRY link=SparseBucket(c,s->Handle);
    while(link->Next!=&s->HashEntry)link=link->Next;
    link->Next=s->HashEntry.Next;
    if(s->Released){RemoveEntryList(&s->ReleaseEntry);c->Deferred.Pending--;InterlockedDecrement(&g->DeferredPending);}
    FreeAddress(g,s->Address,s->Size);RemoveEntryList(&s->Entry);ExFreePoolWithTag(s,GPU_TAG);
}
static VOID ClearSparseBatch(A830_BRIDGE *g,A830_SPARSE *const *sparse,ULONG count) {
    if(!count || !g->Hardware || !g->Hardware->Online)return;
    for(ULONG i=0;i<count;i++) {
        NTSTATUS status=GpuMapRange(g->Hardware,0,sparse[i]->Address,sparse[i]->Size,NULL,0,FALSE,FALSE);
        if(!NT_SUCCESS(status)){GpuSetFault(g->Hardware,(ULONG)status);return;}
    }
    NTSTATUS status=GpuFlushMappings(g->Hardware,0);
    if(!NT_SUCCESS(status))GpuSetFault(g->Hardware,(ULONG)status);
}
static VOID ReleaseSparseList(A830_BRIDGE *g,A830_CLIENT *c,BOOLEAN releasedOnly) {
    PLIST_ENTRY head=releasedOnly?&c->ReleasedSparse:&c->Sparse;
    while(!IsListEmpty(head)) {
        A830_SPARSE *sparse[64];ULONG count=0;
        for(PLIST_ENTRY e=head->Flink;e!=head && count<RTL_NUMBER_OF(sparse);e=e->Flink)
            sparse[count++]=releasedOnly?CONTAINING_RECORD(e,A830_SPARSE,ReleaseEntry):CONTAINING_RECORD(e,A830_SPARSE,Entry);
        ClearSparseBatch(g,sparse,count);
        for(ULONG i=0;i<count;i++)FreeSparse(g,c,sparse[i]);
    }
    if(IsListEmpty(&c->Sparse) && c->SparseRefs){ExFreePoolWithTag(c->SparseRefs,GPU_TAG);c->SparseRefs=NULL;}
}
static VOID CollectSparse(A830_BRIDGE *g,A830_CLIENT *c) {
    ReleaseSparseList(g,c,TRUE);
}
static VOID CleanupSparse(A830_BRIDGE *g,A830_CLIENT *c) {
    ReleaseSparseList(g,c,FALSE);
}
static NTSTATUS ResetSparse(A830_BRIDGE *g,A830_CLIENT *c) {
    for(PLIST_ENTRY e=c->Sparse.Flink;e!=&c->Sparse;e=e->Flink) {
        A830_SPARSE *s=CONTAINING_RECORD(e,A830_SPARSE,Entry);
        NTSTATUS status=GpuMapRange(g->Hardware,0,s->Address,s->Size,NULL,0,s->Zero,FALSE);
        if(!NT_SUCCESS(status)){GpuStop(g->Hardware);return status;}
        ULONG count=(ULONG)(s->Size>>PAGE_SHIFT);
        for(ULONG at=0;at<count;) {
            ULONGLONG page=s->Pages[at];if(!page){at++;continue;}
            ULONG end=at+1;while(end<count && s->Pages[end]==page+end-at)end++;
            status=GpuMapRange(g->Hardware,0,s->Address+((ULONGLONG)at<<PAGE_SHIFT),(ULONGLONG)(end-at)<<PAGE_SHIFT,
                c->Buffers+(ULONG)(page>>32)-1,(ULONGLONG)(ULONG)page<<PAGE_SHIFT,FALSE,FALSE);
            if(!NT_SUCCESS(status)){GpuStop(g->Hardware);return status;}
            at=end;
        }
    }
    return STATUS_SUCCESS;
}
static NTSTATUS BindSparse(A830_BRIDGE *g,A830_CLIENT *c,ULONG count,const GPU_VA_BIND *binds,A830_SPARSE **selected) {
    BOOLEAN replacing=FALSE,needFlush=FALSE;
    for(ULONG i=0;i<count;i++) {
        const GPU_VA_BIND *b=binds+i;A830_SPARSE *s=FindSparse(c,b->Handle);
        if(!s || !b->Size || ((b->Offset|b->BufferOffset|b->Size)&(PAGE_SIZE-1)) || b->Offset>s->Size || b->Size>s->Size-b->Offset || b->Buffer>GPU_MAX_BUFFERS)return STATUS_INVALID_PARAMETER;
        if(b->Buffer) {
            GPU_BO *bo=c->Buffers+b->Buffer-1;
            if(!bo->Mdl || GpuIsDeferred(&c->Deferred,b->Buffer-1,FALSE) || b->BufferOffset>bo->Size || b->Size>bo->Size-b->BufferOffset)return STATUS_INVALID_PARAMETER;
        } else if(b->BufferOffset)return STATUS_INVALID_PARAMETER;
        selected[i]=s;
        if(s->Zero)needFlush=TRUE;
        ULONG at=(ULONG)(b->Offset>>PAGE_SHIFT),pages=(ULONG)(b->Size>>PAGE_SHIFT);
        if(!b->Buffer){replacing=TRUE;needFlush=TRUE;}
        else for(ULONG p=0;!replacing && p<pages;p++)if(s->Pages[at+p]){replacing=TRUE;needFlush=TRUE;}
    }
    if(replacing) {
        GPU *hardware=g->Hardware;
        ULONGLONG waitFence=(ULONGLONG)ReadAcquire64(&c->LastFence);
        if(waitFence && hardware && !FenceComplete(hardware,waitFence)) {
            KeReleaseMutex(&c->ClientLock,FALSE);
            NTSTATUS waited=GpuWait(hardware,waitFence,10000000);
            KeWaitForSingleObject(&c->ClientLock,Executive,KernelMode,FALSE,NULL);
            if(!NT_SUCCESS(waited))return waited;
            if(ReadAcquire8((volatile CHAR *)&c->Draining) || g->Hardware!=hardware || !hardware->Online)return STATUS_DEVICE_NOT_READY;
            needFlush=FALSE;
            for(ULONG i=0;i<count;i++) {
                const GPU_VA_BIND *b=binds+i;A830_SPARSE *s=FindSparse(c,b->Handle);
                if(!s || !b->Size || ((b->Offset|b->BufferOffset|b->Size)&(PAGE_SIZE-1)) || b->Offset>s->Size || b->Size>s->Size-b->Offset || b->Buffer>GPU_MAX_BUFFERS)return STATUS_INVALID_PARAMETER;
                if(b->Buffer) {
                    GPU_BO *bo=c->Buffers+b->Buffer-1;
                    if(!bo->Mdl || GpuIsDeferred(&c->Deferred,b->Buffer-1,FALSE) || b->BufferOffset>bo->Size || b->Size>bo->Size-b->BufferOffset)return STATUS_INVALID_PARAMETER;
                } else if(b->BufferOffset)return STATUS_INVALID_PARAMETER;
                selected[i]=s;
                if(s->Zero || !b->Buffer)needFlush=TRUE;
                else {
                    ULONG at=(ULONG)(b->Offset>>PAGE_SHIFT),pages=(ULONG)(b->Size>>PAGE_SHIFT);
                    for(ULONG p=0;!needFlush && p<pages;p++)if(s->Pages[at+p])needFlush=TRUE;
                }
            }
        }
    }
    GPU_MAP_RANGE local[64],*ranges=local;
    if(count>RTL_NUMBER_OF(local)) {
        ranges=ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,(SIZE_T)count*sizeof(*ranges),GPU_TAG);
        if(!ranges)return STATUS_INSUFFICIENT_RESOURCES;
    }
    for(ULONG i=0;i<count;i++) {
        const GPU_VA_BIND *b=binds+i;A830_SPARSE *s=selected[i];
        ranges[i].Address=s->Address+b->Offset;
        ranges[i].Size=b->Size;
        ranges[i].Buffer=b->Buffer?c->Buffers+b->Buffer-1:NULL;
        ranges[i].Offset=b->BufferOffset;
        ranges[i].Zero=s->Zero;
    }
    NTSTATUS status=GpuMapRanges(g->Hardware,0,ranges,count,needFlush);
    if(ranges!=local)ExFreePoolWithTag(ranges,GPU_TAG);
    if(!NT_SUCCESS(status)){GpuSetFault(g->Hardware,(ULONG)status);return status;}
    for(ULONG i=0;i<count;i++) {
        const GPU_VA_BIND *b=binds+i;A830_SPARSE *s=selected[i];
        ULONG at=(ULONG)(b->Offset>>PAGE_SHIFT),pages=(ULONG)(b->Size>>PAGE_SHIFT);
        ULONGLONG first=((ULONGLONG)b->Buffer<<32)|(b->BufferOffset>>PAGE_SHIFT);
        DropSparseRefs(c,s->Pages+at,pages);
        if(b->Buffer){for(ULONG p=0;p<pages;p++)s->Pages[at+p]=first+p;c->SparseRefs[b->Buffer-1]+=pages;}
        else RtlZeroMemory(s->Pages+at,(SIZE_T)pages*sizeof(*s->Pages));
    }
    CollectClientDeferred(g,c,FALSE,1);return STATUS_SUCCESS;
}
static NTSTATUS SparseIo(A830_BRIDGE *g,A830_CLIENT *c,PIRP request,ULONG code,ULONG inLength,ULONG outLength) {
    PVOID data=request->AssociatedIrp.SystemBuffer;
    if(code==GPU_IOCTL_SPARSE_CAPS && !inLength && outLength>=sizeof(ULONG)) {
        *(PULONG)data=1;request->IoStatus.Information=sizeof(ULONG);return STATUS_SUCCESS;
    }
    if(!g->Hardware || !g->Hardware->Online)return STATUS_DEVICE_NOT_READY;
    if(code==GPU_IOCTL_VA_RESERVE && inLength==sizeof(GPU_VA_RESERVE) && outLength>=sizeof(GPU_VA_ALLOCATION)) {
        GPU_VA_RESERVE v=*(GPU_VA_RESERVE *)data;
        if(!v.Size || v.Size>GPU_CLIENT_VA_SIZE || ((v.Address|v.Size)&(PAGE_SIZE-1)) || v.Reserved || (v.Flags&~1u) || c->NextSparse==0x3fffffff)return STATUS_INVALID_PARAMETER;
        SIZE_T bytes=FIELD_OFFSET(A830_SPARSE,Pages)+(SIZE_T)(v.Size>>PAGE_SHIFT)*sizeof(ULONGLONG);
        A830_SPARSE *s=ExAllocatePool2(POOL_FLAG_NON_PAGED,bytes,GPU_TAG);if(!s)return STATUS_INSUFFICIENT_RESOURCES;
        if(!c->SparseRefs)c->SparseRefs=ExAllocatePool2(POOL_FLAG_NON_PAGED,GPU_MAX_BUFFERS*sizeof(ULONG),GPU_TAG);
        if(!c->SparseRefs){ExFreePoolWithTag(s,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
        s->Address=Address(g,v.Size,v.Address,v.Size>=0x200000?0:MAXULONG);s->Size=v.Size;s->Zero=(v.Flags&1)!=0;
        if(!s->Address){ExFreePoolWithTag(s,GPU_TAG);return STATUS_INSUFFICIENT_RESOURCES;}
        NTSTATUS status=GpuMapRange(g->Hardware,0,s->Address,s->Size,NULL,0,s->Zero,FALSE);
        if(!NT_SUCCESS(status)){FreeAddress(g,s->Address,s->Size);ExFreePoolWithTag(s,GPU_TAG);GpuSetFault(g->Hardware,(ULONG)status);return status;}
        s->Handle=0x40000000|++c->NextSparse;InsertTailList(&c->Sparse,&s->Entry);PushEntryList(SparseBucket(c,s->Handle),&s->HashEntry);
        GPU_VA_ALLOCATION allocation={s->Address,s->Size,s->Handle,0};RtlCopyMemory(data,&allocation,sizeof(allocation));
        request->IoStatus.Information=sizeof(allocation);return STATUS_SUCCESS;
    }
    if(code==GPU_IOCTL_VA_RELEASE && inLength==sizeof(ULONG) && !outLength) {
        A830_SPARSE *s=FindSparse(c,*(PULONG)data);if(!s)return STATUS_INVALID_HANDLE;
        s->Released=TRUE;InsertTailList(&c->ReleasedSparse,&s->ReleaseEntry);c->Deferred.Pending++;InterlockedIncrement(&g->DeferredPending);QueueClientDeferred(g,c);if(c->Deferred.Fence<g->Hardware->Submitted)c->Deferred.Fence=g->Hardware->Submitted;
        CollectClientDeferred(g,c,FALSE,1);return STATUS_SUCCESS;
    }
    if(code!=GPU_IOCTL_VA_BIND || !inLength || inLength%sizeof(GPU_VA_BIND) || outLength)return STATUS_INVALID_PARAMETER;
    ULONG count=inLength/sizeof(GPU_VA_BIND);A830_SPARSE *local[64],**selected=local;
    if(count>RTL_NUMBER_OF(local)) {
        selected=ExAllocatePool2(POOL_FLAG_NON_PAGED|POOL_FLAG_UNINITIALIZED,(SIZE_T)count*sizeof(*selected),GPU_TAG);
        if(!selected)return STATUS_INSUFFICIENT_RESOURCES;
    }
    NTSTATUS status=BindSparse(g,c,count,data,selected);
    if(selected!=local)ExFreePoolWithTag(selected,GPU_TAG);
    return status;
}
