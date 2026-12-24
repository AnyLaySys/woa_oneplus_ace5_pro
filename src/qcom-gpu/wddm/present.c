#include "adapter.h"
#include "a830-blit.h"

static BOOLEAN IsRgba4(ULONG format) {
    return format==D3DDDIFMT_A8B8G8R8;
}
static BOOLEAN IsBgra4(ULONG format) {
    return format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_X8R8G8B8;
}
static BOOLEAN IsRgb4(ULONG format) {
    return IsBgra4(format) || IsRgba4(format);
}
static ULONG SwapRedBlue(ULONG pixel) {
    return (pixel & 0xff00ff00u) | ((pixel & 0xffu) << 16) | ((pixel >> 16) & 0xffu);
}
static BOOLEAN CompatibleFormats(ULONG srcFormat,ULONG dstFormat) {
    if(srcFormat==dstFormat)return A830PixelBytes(srcFormat)>=4;
    return IsRgb4(srcFormat) && IsRgb4(dstFormat);
}
static NTSTATUS SurfaceAddress(A830_ADAPTER *a,A830_ALLOCATION *allocation,ULONG segmentId,ULONGLONG physicalAddress,
    const RECT *rect,BOOLEAN requireResident,PVOID *map,ULONG *pitch,ULONG *format,A830_ALLOCATION **owned,
    ULONGLONG *sharedAddress,SIZE_T *bytes,BOOLEAN *sharedMap) {
    if(!allocation)return STATUS_INVALID_PARAMETER;
    if(allocation->Resource.Flags&A830_RESOURCE_UBWC)return STATUS_NOT_SUPPORTED;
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
        *sharedAddress=physicalAddress;*sharedMap=TRUE;return STATUS_SUCCESS;
    }
    return requireResident?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830Present(HANDLE context,DXGKARG_PRESENT *p) {
    if(p->Flags.Flip || p->Flags.FlipWithMultiPlaneOverlay) {
        p->pDmaBuffer=NULL;return STATUS_SUCCESS;
    }
    BOOLEAN fill=p->Flags.ColorFill!=0;
    if((!p->Flags.Blt && !fill) || p->Flags.SrcColorKey || p->Flags.DstColorKey ||
       (fill && (p->Flags.LinearToSrgb || p->Flags.Rotate)))
        return STATUS_NOT_SUPPORTED;
    A830_CONTEXT *c=context;
    if((p->SubRectCnt && (!p->pDstSubRects || p->MultipassOffset>=p->SubRectCnt)) ||
        (!p->SubRectCnt && p->MultipassOffset))
        return STATUS_INVALID_PARAMETER;
    ULONG start=p->MultipassOffset;
    ULONG batch=p->SubRectCnt?min(p->SubRectCnt-start,(ULONG)A830_PRESENT_RECTS):1;
    if(!p->pDmaBuffer || !p->pDmaBufferPrivateData || p->DmaSize<sizeof(ULONG) || p->DmaBufferPrivateDataSize<A830PresentDmaBytes(batch))
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    A830_ALLOCATION *srcAlloc=NULL,*dstAlloc=NULL;
    ULONG srcSeg=0,dstSeg=0;ULONGLONG srcPhys=0,dstPhys=0;
    BOOLEAN requireResident=!c || c->Virtual || c->System || c->Completion!=NULL;
    if((!c || c->Virtual || c->System) && p->pAllocationInfo) {
        const DXGK_PRESENTALLOCATIONINFO *src=p->pAllocationInfo+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_PRESENTALLOCATIONINFO *dst=p->pAllocationInfo+DXGK_PRESENT_DESTINATION_INDEX;
        if(!fill){srcAlloc=src->hDeviceSpecificAllocation;srcSeg=src->SegmentId;srcPhys=src->PhysicalAddress.QuadPart;}
        dstAlloc=dst->hDeviceSpecificAllocation;dstSeg=dst->SegmentId;dstPhys=dst->PhysicalAddress.QuadPart;
    } else {
        if(!p->pAllocationList)return STATUS_INVALID_PARAMETER;
        const DXGK_ALLOCATIONLIST *src=p->pAllocationList+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_ALLOCATIONLIST *dst=p->pAllocationList+DXGK_PRESENT_DESTINATION_INDEX;
        if(!fill){srcAlloc=src->hDeviceSpecificAllocation;srcSeg=src->SegmentId;srcPhys=src->PhysicalAddress.QuadPart;}
        dstAlloc=dst->hDeviceSpecificAllocation;dstSeg=dst->SegmentId;dstPhys=dst->PhysicalAddress.QuadPart;
    }

    if(!dstAlloc || (!fill && (!srcAlloc || srcAlloc->Adapter!=dstAlloc->Adapter)))return STATUS_INVALID_PARAMETER;
    A830_ADAPTER *a=dstAlloc->Adapter;
    if(!a || (c && c->Adapter!=a))return STATUS_INVALID_PARAMETER;
    A830_PRESENT_DMA *present=p->pDmaBufferPrivateData;
    A830_DMA *dma=&present->Dma;RtlZeroMemory(dma,sizeof(*dma));
    NTSTATUS status;
    if(!fill) {
        status=SurfaceAddress(a,srcAlloc,srcSeg,srcPhys,&p->SrcRect,requireResident,&dma->Source,&dma->SourcePitch,
            &dma->SourceFormat,&dma->SourceAllocation,&dma->SourceShared,&dma->SourceBytes,&dma->SourceSharedMap);
        if(!NT_SUCCESS(status))return status;
    }
    status=SurfaceAddress(a,dstAlloc,dstSeg,dstPhys,&p->DstRect,requireResident,&dma->Destination,&dma->DestinationPitch,
        &dma->DestinationFormat,&dma->DestinationAllocation,&dma->DestinationShared,&dma->DestinationBytes,&dma->DestinationSharedMap);
    if(!NT_SUCCESS(status))return status;
    if(fill) {
        if(!IsRgb4(dma->DestinationFormat))return STATUS_NOT_SUPPORTED;
        dma->ColorFill=TRUE;dma->Value=p->Color;
    } else if(!CompatibleFormats(dma->SourceFormat,dma->DestinationFormat))return STATUS_NOT_SUPPORTED;

    ULONG outCount=0;
    for(ULONG i=0;i<batch;i++) {
        RECT rect=p->SubRectCnt?p->pDstSubRects[start+i]:p->DstRect;
        rect.left=max(rect.left,p->DstRect.left);
        rect.top=max(rect.top,p->DstRect.top);
        rect.right=min(rect.right,p->DstRect.right);
        rect.bottom=min(rect.bottom,p->DstRect.bottom);
        if(rect.right<=rect.left || rect.bottom<=rect.top)continue;
        rect.left-=p->DstRect.left;rect.right-=p->DstRect.left;
        rect.top-=p->DstRect.top;rect.bottom-=p->DstRect.top;
        present->Rects[outCount++]=rect;
    }

    dma->Operation=6;dma->Count=outCount;
    dma->SourceRect=p->SrcRect;dma->DestinationRect=p->DstRect;
    *(PULONG)p->pDmaBuffer=0;p->pDmaBuffer=(PUCHAR)p->pDmaBuffer+sizeof(ULONG);
    p->pDmaBufferPrivateData=(PUCHAR)p->pDmaBufferPrivateData+A830PresentDmaBytes(outCount);
    if(p->SubRectCnt && start+batch<p->SubRectCnt) {
        p->MultipassOffset=start+batch;return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    }
    p->MultipassOffset=0;return STATUS_SUCCESS;
}
NTSTATUS A830PatchPresent(HANDLE adapter,const DXGKARG_PATCH *p) {
    A830_ADAPTER *a=adapter;
    if(p->DmaBufferSubmissionStartOffset>p->DmaBufferSubmissionEndOffset ||
        p->DmaBufferSubmissionEndOffset>p->DmaBufferSize ||
        p->DmaBufferPrivateDataSubmissionStartOffset ||
        p->DmaBufferPrivateDataSubmissionEndOffset>p->DmaBufferPrivateDataSize ||
        !A830ValidPresentDma(p->pDmaBufferPrivateData,p->DmaBufferPrivateDataSubmissionEndOffset))
        return STATUS_INVALID_PARAMETER;
    A830_DMA *dma=p->pDmaBufferPrivateData;
    if(p->pAllocationList && p->AllocationListSize>DXGK_PRESENT_DESTINATION_INDEX &&
        (dma->ColorFill || p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation) &&
        p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation) {
        const DXGK_ALLOCATIONLIST *src=p->pAllocationList+DXGK_PRESENT_SOURCE_INDEX;
        const DXGK_ALLOCATIONLIST *dst=p->pAllocationList+DXGK_PRESENT_DESTINATION_INDEX;
        NTSTATUS status;
        if(!dma->ColorFill) {
            status=SurfaceAddress(a,src->hDeviceSpecificAllocation,src->SegmentId,src->PhysicalAddress.QuadPart,
                &dma->SourceRect,TRUE,&dma->Source,&dma->SourcePitch,&dma->SourceFormat,&dma->SourceAllocation,
                &dma->SourceShared,&dma->SourceBytes,&dma->SourceSharedMap);
            if(!NT_SUCCESS(status))return status;
        }
        status=SurfaceAddress(a,dst->hDeviceSpecificAllocation,dst->SegmentId,dst->PhysicalAddress.QuadPart,
            &dma->DestinationRect,TRUE,&dma->Destination,&dma->DestinationPitch,&dma->DestinationFormat,&dma->DestinationAllocation,
            &dma->DestinationShared,&dma->DestinationBytes,&dma->DestinationSharedMap);
        if(!NT_SUCCESS(status))return status;
    }
    if(!(dma->ColorFill || dma->SourceAllocation || dma->Source || dma->SourceSharedMap) ||
        !(dma->DestinationAllocation || dma->Destination || dma->DestinationSharedMap))
        return STATUS_INVALID_PARAMETER;
    BOOLEAN compatible=dma->ColorFill?IsRgb4(dma->DestinationFormat):
        CompatibleFormats(dma->SourceFormat,dma->DestinationFormat);
    return compatible?STATUS_SUCCESS:STATUS_NOT_SUPPORTED;
}
NTSTATUS A830PinPresent(A830_DMA *dma) {
    if(dma->Operation!=6)return STATUS_SUCCESS;
    A830_ALLOCATION *allocations[]={dma->SourceAllocation,dma->DestinationAllocation};
    for(ULONG i=dma->ColorFill?1:0;i<RTL_NUMBER_OF(allocations);i++) {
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
static A830_BLIT_SURFACE PresentSurface(const A830_ALLOCATION *allocation) {
    const A830_RESOURCE *resource = &allocation->Resource;
    A830_BLIT_SURFACE surface = {allocation->Buffer.Address, resource->Size, resource->Pitch,
        resource->Width, resource->Height, IsBgra4(resource->Format)};
    return surface;
}

static A830_BLIT_RECT OffsetRect(const RECT *rect, const RECT *origin) {
    A830_BLIT_RECT result = {(ULONG)origin->left + (ULONG)rect->left,
        (ULONG)origin->top + (ULONG)rect->top, (ULONG)origin->left + (ULONG)rect->right,
        (ULONG)origin->top + (ULONG)rect->bottom};
    return result;
}

BOOLEAN A830CanHardwarePresent(const A830_DMA *dma) {
    if (!dma || !dma->Count || dma->Count > A830_PRESENT_RECTS ||
        !dma->DestinationPinned ||
        !IsRgb4(dma->DestinationFormat))
        return FALSE;
    const A830_BLIT_SURFACE destination = PresentSurface(dma->DestinationAllocation);
    if (!A830BlitSurfaceValid(&destination))
        return FALSE;
    A830_BLIT_SURFACE source = {0};
    if (!dma->ColorFill) {
        if (!dma->SourcePinned || !IsRgb4(dma->SourceFormat) ||
            dma->SourceRect.right - dma->SourceRect.left != dma->DestinationRect.right - dma->DestinationRect.left ||
            dma->SourceRect.bottom - dma->SourceRect.top != dma->DestinationRect.bottom - dma->DestinationRect.top)
            return FALSE;
        source = PresentSurface(dma->SourceAllocation);
        if (!A830BlitSurfaceValid(&source))
            return FALSE;
        GPU_U64 srcEnd = source.Address + (GPU_U64)source.Pitch * source.Height;
        GPU_U64 dstEnd = destination.Address + (GPU_U64)destination.Pitch * destination.Height;
        if (source.Address < dstEnd && destination.Address < srcEnd)
            return FALSE;
    }
    for (unsigned i = 0; i < dma->Count; i++) {
        const RECT *rect = &((const A830_PRESENT_DMA *)dma)->Rects[i];
        if (rect->left < 0 || rect->top < 0 ||
            rect->right > dma->DestinationRect.right - dma->DestinationRect.left ||
            rect->bottom > dma->DestinationRect.bottom - dma->DestinationRect.top)
            return FALSE;
        A830_BLIT_RECT dst = OffsetRect(rect, &dma->DestinationRect);
        if (!A830BlitRectValid(&dst, &destination))
            return FALSE;
        if (!dma->ColorFill) {
            A830_BLIT_RECT src = OffsetRect(rect, &dma->SourceRect);
            if (!A830BlitRectValid(&src, &source))
                return FALSE;
        }
    }
    return TRUE;
}

unsigned A830BuildPresentBlit(A830_ADAPTER *adapter, const A830_DMA *dma, ULONG slot) {
    if (!A830CanHardwarePresent(dma))
        return 0;
    A830_BLIT_SURFACE source = {0};
    if (!dma->ColorFill)
        source = PresentSurface(dma->SourceAllocation);
    const A830_BLIT_SURFACE destination = PresentSurface(dma->DestinationAllocation);
    A830_BLIT_RECT src[A830_PRESENT_RECTS], dst[A830_PRESENT_RECTS];
    for (unsigned i = 0; i < dma->Count; i++) {
        const RECT *rect = &((const A830_PRESENT_DMA *)dma)->Rects[i];
        if (!dma->ColorFill) src[i] = OffsetRect(rect, &dma->SourceRect);
        dst[i] = OffsetRect(rect, &dma->DestinationRect);
    }
    GPU_BO *commands = &adapter->Memory.Commands;
    ULONG offset = (slot & 15u) * 4096u;
    if (!commands->Cpu || offset + 4096u > commands->Size)
        return 0;
    return A830BuildBlit((GPU_U32 *)(commands->Cpu + offset), 1024u, dma->Count,
        dma->ColorFill ? NULL : &source, src, &destination, dst, SwapRedBlue(dma->Value));
}

NTSTATUS A830CopyPresent(const A830_DMA *dma) {
    if(!dma->Count)return STATUS_SUCCESS;
    if(!dma->Destination || dma->Count>A830_PRESENT_RECTS)return STATUS_INVALID_PARAMETER;
    if(dma->ColorFill) {
        if(!IsRgb4(dma->DestinationFormat))return STATUS_INVALID_PARAMETER;
        ULONG pixel=IsRgba4(dma->DestinationFormat)?SwapRedBlue(dma->Value):dma->Value;
        for(ULONG i=0;i<dma->Count;i++) {
            const RECT *rect=((const A830_PRESENT_DMA *)dma)->Rects+i;
            if(rect->left<0 || rect->top<0 || rect->right<=rect->left || rect->bottom<=rect->top ||
               rect->right>dma->DestinationRect.right-dma->DestinationRect.left ||
               rect->bottom>dma->DestinationRect.bottom-dma->DestinationRect.top)return STATUS_INVALID_PARAMETER;
            A830_BLIT_RECT dst=OffsetRect(rect,&dma->DestinationRect);
            if((ULONGLONG)(dst.Bottom-1)*dma->DestinationPitch+dst.Right*4ull>dma->DestinationBytes)return STATUS_INVALID_PARAMETER;
            for(ULONG y=dst.Top;y<dst.Bottom;y++)
                RtlFillMemoryUlong((PUCHAR)dma->Destination+(SIZE_T)y*dma->DestinationPitch+(SIZE_T)dst.Left*4,
                    (SIZE_T)(dst.Right-dst.Left)*4,pixel);
        }
        KeMemoryBarrier();return STATUS_SUCCESS;
    }
    if(!dma->Source)return STATUS_INVALID_PARAMETER;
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
        const RECT *rect=((const A830_PRESENT_DMA *)dma)->Rects+i;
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
            ULONGLONG stepX=stretch?(((ULONGLONG)srcW<<32)/dstW):(1ULL<<32);
            ULONGLONG stepY=stretch?(((ULONGLONG)srcH<<32)/dstH):(1ULL<<32);
            ULONGLONG posY=(ULONGLONG)rect->top*stepY;
            for(LONG y=rect->top;y<rect->bottom;y++,posY+=stepY) {
                ULONG sy=(ULONG)(posY>>32);
                if(sy>=srcH)sy=srcH-1;
                const UCHAR *srcRow=(const UCHAR *)dma->Source+srcBase+(SIZE_T)sy*dma->SourcePitch;
                UCHAR *dstRow=(UCHAR *)dma->Destination+dstBase+(SIZE_T)y*dma->DestinationPitch;
                if(bpp==4) {
                    if(!stretch) {
                        const ULONG *s=(const ULONG *)(srcRow+(SIZE_T)rect->left*4);
                        ULONG *d=(ULONG *)(dstRow+(SIZE_T)rect->left*4);
                        for(LONG n=rect->right-rect->left;n>0;n--,s++,d++)*d=SwapRedBlue(*s);
                    } else {
                        ULONGLONG posX=(ULONGLONG)rect->left*stepX;
                        ULONG *d=(ULONG *)(dstRow+(SIZE_T)rect->left*4);
                        for(LONG x=rect->left;x<rect->right;x++,posX+=stepX,d++) {
                            ULONG sx=(ULONG)(posX>>32);
                            if(sx>=srcW)sx=srcW-1;
                            ULONG px=*(const ULONG *)(srcRow+(SIZE_T)sx*4);
                            *d=swapRB?SwapRedBlue(px):px;
                        }
                    }
                } else {
                    ULONGLONG posX=(ULONGLONG)rect->left*stepX;
                    ULONGLONG *d=(ULONGLONG *)(dstRow+(SIZE_T)rect->left*8);
                    for(LONG x=rect->left;x<rect->right;x++,posX+=stepX,d++) {
                        ULONG sx=(ULONG)(posX>>32);
                        if(sx>=srcW)sx=srcW-1;
                        *d=*(const ULONGLONG *)(srcRow+(SIZE_T)sx*8);
                    }
                }
            }
        }
    }
    KeMemoryBarrier();return STATUS_SUCCESS;
}
