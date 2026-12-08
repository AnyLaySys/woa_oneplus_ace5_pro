#include "adapter.h"

static BOOLEAN IsRgba4(ULONG format) {
    return format==D3DDDIFMT_A8B8G8R8;
}
static BOOLEAN IsBgra4(ULONG format) {
    return format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_X8R8G8B8;
}
static BOOLEAN CompatibleFormats(ULONG srcFormat,ULONG dstFormat) {
    if(srcFormat==dstFormat)return A830PixelBytes(srcFormat)>=4;
    if((IsBgra4(srcFormat) || IsRgba4(srcFormat)) && (IsBgra4(dstFormat) || IsRgba4(dstFormat)))return TRUE;
    return FALSE;
}
static NTSTATUS SurfaceAddress(A830_ADAPTER *a,A830_ALLOCATION *allocation,ULONG segmentId,ULONGLONG physicalAddress,
    const RECT *rect,BOOLEAN requireResident,PVOID *map,ULONG *pitch,ULONG *format,A830_ALLOCATION **owned,
    ULONGLONG *sharedAddress,SIZE_T *bytes,BOOLEAN *sharedMap) {
    if(!allocation)return STATUS_INVALID_PARAMETER;
    ULONG bpp=A830PixelBytes(allocation->Resource.Format);
    if(bpp<4 || rect->left<0 || rect->top<0 || rect->right<=rect->left || rect->bottom<=rect->top ||
        (ULONG)rect->right>allocation->Resource.Width || (ULONG)rect->bottom>allocation->Resource.Height ||
        allocation->Resource.Width>MAXULONG/bpp || allocation->Resource.Pitch<allocation->Resource.Width*bpp ||
        allocation->Resource.Height>allocation->Resource.Size/allocation->Resource.Pitch)
        return STATUS_INVALID_PARAMETER;
    *owned=NULL;*sharedAddress=0;*sharedMap=FALSE;*map=NULL;
    *bytes=allocation->Resource.Size;*pitch=allocation->Resource.Pitch;*format=allocation->Resource.Format;
    if(allocation->Buffer.Mdl) {
        *map=allocation->Buffer.Cpu;*owned=allocation;return STATUS_SUCCESS;
    }
    if(segmentId==1) {
        ULONGLONG offset=physicalAddress;
        if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
        if(!a->Memory.Segment.Cpu || offset>A830_SEGMENT_BYTES || allocation->Resource.Size>A830_SEGMENT_BYTES-offset)
            return STATUS_INVALID_PARAMETER;
        *map=a->Memory.Segment.Cpu+(SIZE_T)offset;return STATUS_SUCCESS;
    }
    if(segmentId==2) {
        /* A DMA packet can be resubmitted after preemption. Keep the aperture
           address so each worker execution maps a fresh temporary MDL. */
        *sharedAddress=physicalAddress;*sharedMap=TRUE;return STATUS_SUCCESS;
    }
    return requireResident?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830Present(HANDLE context,DXGKARG_PRESENT *p) {
    if(p->Flags.Flip) {
        p->pDmaBuffer=NULL;return STATUS_SUCCESS;
    }
    if(!p->Flags.Blt || p->Flags.ColorFill || p->Flags.SrcColorKey || p->Flags.DstColorKey)
        return STATUS_NOT_SUPPORTED;
    A830_CONTEXT *c=context;
    if((p->SubRectCnt && (!p->pDstSubRects || p->MultipassOffset>=p->SubRectCnt)) ||
        (!p->SubRectCnt && p->MultipassOffset))
        return STATUS_INVALID_PARAMETER;
    if(!p->pDmaBuffer || !p->pDmaBufferPrivateData || p->DmaSize<sizeof(ULONG) || p->DmaBufferPrivateDataSize<sizeof(A830_DMA))
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    A830_ALLOCATION *srcAlloc=NULL,*dstAlloc=NULL;
    ULONG srcSeg=0,dstSeg=0;ULONGLONG srcPhys=0,dstPhys=0;
    BOOLEAN requireResident=!c || c->Virtual || c->System;
    if(requireResident) {
        if(!p->pAllocationInfo)return STATUS_INVALID_PARAMETER;
        const DXGK_PRESENTALLOCATIONINFO *src=p->pAllocationInfo+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_PRESENTALLOCATIONINFO *dst=p->pAllocationInfo+DXGK_PRESENT_DESTINATION_INDEX;
        srcAlloc=src->hDeviceSpecificAllocation;srcSeg=src->SegmentId;srcPhys=src->PhysicalAddress.QuadPart;
        dstAlloc=dst->hDeviceSpecificAllocation;dstSeg=dst->SegmentId;dstPhys=dst->PhysicalAddress.QuadPart;
    } else {
        if(!p->pAllocationList)return STATUS_INVALID_PARAMETER;
        const DXGK_ALLOCATIONLIST *src=p->pAllocationList+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_ALLOCATIONLIST *dst=p->pAllocationList+DXGK_PRESENT_DESTINATION_INDEX;
        srcAlloc=src->hDeviceSpecificAllocation;srcSeg=src->SegmentId;srcPhys=src->PhysicalAddress.QuadPart;
        dstAlloc=dst->hDeviceSpecificAllocation;dstSeg=dst->SegmentId;dstPhys=dst->PhysicalAddress.QuadPart;
    }

    if(!srcAlloc || !dstAlloc || srcAlloc->Adapter!=dstAlloc->Adapter)return STATUS_INVALID_PARAMETER;
    A830_ADAPTER *a=srcAlloc->Adapter;
    if(!a || (c && c->Adapter!=a))return STATUS_INVALID_PARAMETER;
    A830_DMA *dma=p->pDmaBufferPrivateData;RtlZeroMemory(dma,sizeof(*dma));
    NTSTATUS status=SurfaceAddress(a,srcAlloc,srcSeg,srcPhys,&p->SrcRect,requireResident,&dma->Source,&dma->SourcePitch,
        &dma->SourceFormat,&dma->SourceAllocation,&dma->SourceShared,&dma->SourceBytes,&dma->SourceSharedMap);
    if(!NT_SUCCESS(status))return status;
    status=SurfaceAddress(a,dstAlloc,dstSeg,dstPhys,&p->DstRect,requireResident,&dma->Destination,&dma->DestinationPitch,
        &dma->DestinationFormat,&dma->DestinationAllocation,&dma->DestinationShared,&dma->DestinationBytes,&dma->DestinationSharedMap);
    if(!NT_SUCCESS(status))return status;
    if(!CompatibleFormats(dma->SourceFormat,dma->DestinationFormat))return STATUS_NOT_SUPPORTED;

    ULONG start=p->MultipassOffset;
    ULONG batch=p->SubRectCnt?min(p->SubRectCnt-start,(ULONG)A830_PRESENT_RECTS):1;
    ULONG outCount=0;
    for(ULONG i=0;i<batch;i++) {
        RECT rect=p->SubRectCnt?p->pDstSubRects[start+i]:p->DstRect;
        if(rect.left<p->DstRect.left)rect.left=p->DstRect.left;
        if(rect.top<p->DstRect.top)rect.top=p->DstRect.top;
        if(rect.right>p->DstRect.right)rect.right=p->DstRect.right;
        if(rect.bottom>p->DstRect.bottom)rect.bottom=p->DstRect.bottom;
        if(rect.right<=rect.left || rect.bottom<=rect.top)continue;
        rect.left-=p->DstRect.left;rect.right-=p->DstRect.left;
        rect.top-=p->DstRect.top;rect.bottom-=p->DstRect.top;
        dma->Rects[outCount++]=rect;
    }

    dma->Operation=6;dma->Count=outCount;
    dma->SourceRect=p->SrcRect;dma->DestinationRect=p->DstRect;
    *(PULONG)p->pDmaBuffer=0;p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+sizeof(ULONG);
    p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+sizeof(*dma);
    if(p->SubRectCnt && start+batch<p->SubRectCnt) {
        p->MultipassOffset=start+batch;return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    }
    p->MultipassOffset=0;return STATUS_SUCCESS;
}
NTSTATUS A830PatchPresent(HANDLE adapter,const DXGKARG_PATCH *p) {
    A830_ADAPTER *a=adapter;
    if(p->DmaBufferSubmissionStartOffset>p->DmaBufferSubmissionEndOffset ||
        p->DmaBufferSubmissionEndOffset>p->DmaBufferSize ||
        p->DmaBufferPrivateDataSubmissionStartOffset || p->DmaBufferPrivateDataSubmissionEndOffset!=sizeof(A830_DMA) ||
        p->DmaBufferPrivateDataSize<sizeof(A830_DMA))
        return STATUS_INVALID_PARAMETER;
    A830_DMA *dma=p->pDmaBufferPrivateData;
    if(p->pAllocationList && p->AllocationListSize>DXGK_PRESENT_DESTINATION_INDEX &&
        p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation &&
        p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation) {
        const DXGK_ALLOCATIONLIST *src=p->pAllocationList+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_ALLOCATIONLIST *dst=p->pAllocationList+DXGK_PRESENT_DESTINATION_INDEX;
        NTSTATUS status=SurfaceAddress(a,src->hDeviceSpecificAllocation,src->SegmentId,src->PhysicalAddress.QuadPart,
            &dma->SourceRect,TRUE,&dma->Source,&dma->SourcePitch,&dma->SourceFormat,&dma->SourceAllocation,
            &dma->SourceShared,&dma->SourceBytes,&dma->SourceSharedMap);
        if(!NT_SUCCESS(status))return status;
        status=SurfaceAddress(a,dst->hDeviceSpecificAllocation,dst->SegmentId,dst->PhysicalAddress.QuadPart,
            &dma->DestinationRect,TRUE,&dma->Destination,&dma->DestinationPitch,&dma->DestinationFormat,&dma->DestinationAllocation,
            &dma->DestinationShared,&dma->DestinationBytes,&dma->DestinationSharedMap);
        if(!NT_SUCCESS(status))return status;
    }
    if(!(dma->SourceAllocation || dma->Source || dma->SourceSharedMap) ||
        !(dma->DestinationAllocation || dma->Destination || dma->DestinationSharedMap))
        return STATUS_INVALID_PARAMETER;
    return CompatibleFormats(dma->SourceFormat,dma->DestinationFormat)?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
}
NTSTATUS A830PinPresent(A830_DMA *dma) {
    if(dma->Operation!=6)return STATUS_SUCCESS;
    A830_ALLOCATION *allocations[]={dma->SourceAllocation,dma->DestinationAllocation};
    for(ULONG i=0;i<RTL_NUMBER_OF(allocations);i++) {
        if(allocations[i]) {
            SIZE_T bytes=i==0?dma->SourceBytes:dma->DestinationBytes;
            if(!allocations[i]->Buffer.Mdl || !allocations[i]->Buffer.Cpu || bytes>allocations[i]->Buffer.Size)
                return STATUS_INVALID_HANDLE;
            InterlockedIncrement(&allocations[i]->ScanoutReferences);
            if(i==0){dma->SourcePinned=TRUE;dma->Source=allocations[i]->Buffer.Cpu;}
            else {dma->DestinationPinned=TRUE;dma->Destination=allocations[i]->Buffer.Cpu;}
        } else {
            BOOLEAN ok=i==0?(dma->Source!=NULL || dma->SourceSharedMap):(dma->Destination!=NULL || dma->DestinationSharedMap);
            if(!ok)return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}
VOID A830ReleasePresent(A830_DMA *dma) {
    A830ReleasePaging(dma);
    if(dma->SourcePinned){InterlockedDecrement(&dma->SourceAllocation->ScanoutReferences);dma->SourcePinned=FALSE;}
    if(dma->DestinationPinned){InterlockedDecrement(&dma->DestinationAllocation->ScanoutReferences);dma->DestinationPinned=FALSE;}
}
NTSTATUS A830MapPresent(A830_ADAPTER *a,A830_DMA *dma) {
    if(dma->SourceMdl || dma->DestinationMdl)return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS status=STATUS_SUCCESS;
    if(dma->SourceSharedMap)status=A830MapSharedCpu(a,dma->SourceShared,dma->SourceBytes,&dma->Source,&dma->SourceMdl);
    if(NT_SUCCESS(status) && dma->DestinationSharedMap)
        status=A830MapSharedCpu(a,dma->DestinationShared,dma->DestinationBytes,&dma->Destination,&dma->DestinationMdl);
    if(!NT_SUCCESS(status))A830ReleasePaging(dma);
    return status;
}
NTSTATUS A830CopyPresent(const A830_DMA *dma) {
    if(!dma->Count)return STATUS_SUCCESS;
    if(!dma->Source || !dma->Destination || dma->Count>A830_PRESENT_RECTS)return STATUS_INVALID_PARAMETER;
    ULONG bpp=A830PixelBytes(dma->SourceFormat);
    if(bpp<4 || bpp!=A830PixelBytes(dma->DestinationFormat))return STATUS_INVALID_PARAMETER;
    ULONG srcW=(ULONG)(dma->SourceRect.right-dma->SourceRect.left);
    ULONG srcH=(ULONG)(dma->SourceRect.bottom-dma->SourceRect.top);
    ULONG dstW=(ULONG)(dma->DestinationRect.right-dma->DestinationRect.left);
    ULONG dstH=(ULONG)(dma->DestinationRect.bottom-dma->DestinationRect.top);
    if(!srcW || !srcH || !dstW || !dstH)return STATUS_INVALID_PARAMETER;

    BOOLEAN swapRB=bpp==4 && IsRgba4(dma->SourceFormat)!=IsRgba4(dma->DestinationFormat);
    BOOLEAN stretch=srcW!=dstW || srcH!=dstH;
    SIZE_T srcBase=(SIZE_T)dma->SourceRect.top*dma->SourcePitch+(SIZE_T)dma->SourceRect.left*bpp;
    SIZE_T dstBase=(SIZE_T)dma->DestinationRect.top*dma->DestinationPitch+(SIZE_T)dma->DestinationRect.left*bpp;
    SIZE_T srcEnd=srcBase+(SIZE_T)(srcH-1)*dma->SourcePitch+(SIZE_T)srcW*bpp;
    SIZE_T dstEnd=dstBase+(SIZE_T)(dstH-1)*dma->DestinationPitch+(SIZE_T)dstW*bpp;
    if((dma->SourceBytes && srcEnd>dma->SourceBytes) || (dma->DestinationBytes && dstEnd>dma->DestinationBytes))
        return STATUS_INVALID_PARAMETER;

    for(ULONG i=0;i<dma->Count;i++) {
        const RECT *rect=dma->Rects+i;
        if(rect->left<0 || rect->top<0 || rect->right<=rect->left || rect->bottom<=rect->top ||
            (ULONG)rect->right>dstW || (ULONG)rect->bottom>dstH)return STATUS_INVALID_PARAMETER;
        if(!stretch && !swapRB) {
            if(dma->Destination==dma->Source && dstBase==srcBase && dma->DestinationPitch==dma->SourcePitch)continue;
            SIZE_T rowBytes=(SIZE_T)(rect->right-rect->left)*bpp;
            const UCHAR *src=(const UCHAR *)dma->Source+srcBase+(SIZE_T)rect->top*dma->SourcePitch+(SIZE_T)rect->left*bpp;
            UCHAR *dst=(UCHAR *)dma->Destination+dstBase+(SIZE_T)rect->top*dma->DestinationPitch+(SIZE_T)rect->left*bpp;
            if(rowBytes==dma->DestinationPitch && rowBytes==dma->SourcePitch)
                RtlMoveMemory(dst,src,rowBytes*(SIZE_T)(rect->bottom-rect->top));
            else for(LONG y=rect->top;y<rect->bottom;y++,dst+=dma->DestinationPitch,src+=dma->SourcePitch)
                RtlMoveMemory(dst,src,rowBytes);
        } else {
            for(LONG y=rect->top;y<rect->bottom;y++) {
                ULONG sy=stretch?(ULONG)(((ULONGLONG)y*srcH)/dstH):(ULONG)y;
                const UCHAR *srcRow=(const UCHAR *)dma->Source+srcBase+(SIZE_T)sy*dma->SourcePitch;
                UCHAR *dstRow=(UCHAR *)dma->Destination+dstBase+(SIZE_T)y*dma->DestinationPitch;
                if(bpp==4) {
                    for(LONG x=rect->left;x<rect->right;x++) {
                        ULONG sx=stretch?(ULONG)(((ULONGLONG)x*srcW)/dstW):(ULONG)x;
                        ULONG px=*(const ULONG *)(srcRow+(SIZE_T)sx*4);
                        if(swapRB)px=(px&0xFF00FF00u)|((px&0x00FF0000u)>>16)|((px&0x000000FFu)<<16);
                        *(ULONG *)(dstRow+(SIZE_T)x*4)=px;
                    }
                } else {
                    for(LONG x=rect->left;x<rect->right;x++) {
                        ULONG sx=(ULONG)(((ULONGLONG)x*srcW)/dstW);
                        *(ULONGLONG *)(dstRow+(SIZE_T)x*8)=*(const ULONGLONG *)(srcRow+(SIZE_T)sx*8);
                    }
                }
            }
        }
    }
    KeMemoryBarrier();return STATUS_SUCCESS;
}
