#include "adapter.h"
#include "dpu.h"

const ULONG A830RefreshRates[4]={120,90,72,60};
ULONG A830RefreshRate(const A830_ADAPTER *a) {return (ULONG)ReadAcquire(&a->RefreshRate);}
D3DKMDT_VIDEO_SIGNAL_INFO A830SignalAtRate(const A830_ADAPTER *a,ULONG hz) {
    D3DKMDT_VIDEO_SIGNAL_INFO s={0};s.VideoStandard=D3DKMDT_VSS_OTHER;
    s.ActiveSize.cx=a->DisplayInfo.Width;s.ActiveSize.cy=a->DisplayInfo.Height;
    s.TotalSize.cx=s.ActiveSize.cx+80;s.TotalSize.cy=s.ActiveSize.cy+20;
    s.PixelRate=(UINT64)s.TotalSize.cx*s.TotalSize.cy*hz/10000*10000;
    s.VSyncFreq.Numerator=(UINT)s.PixelRate;s.VSyncFreq.Denominator=s.TotalSize.cx*s.TotalSize.cy;
    s.HSyncFreq.Numerator=(UINT)s.PixelRate;s.HSyncFreq.Denominator=s.TotalSize.cx;s.ScanLineOrdering=D3DDDI_VSSLO_PROGRESSIVE;

    return s;
}
D3DKMDT_VIDEO_SIGNAL_INFO A830Signal(const A830_ADAPTER *a) {return A830SignalAtRate(a,A830RefreshRate(a));}

BOOLEAN A830RotationSupported(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rotation) {
    if(rotation==D3DKMDT_VPPR_IDENTITY)return TRUE;
    return rotation>=D3DKMDT_VPPR_ROTATE90 && rotation<=D3DKMDT_VPPR_ROTATE270;
}
VOID A830Edid(const A830_ADAPTER *a,UCHAR e[128]) {
    RtlZeroMemory(e,128);for(ULONG i=1;i<7;i++)e[i]=0xff;
    e[8]=9;e[9]=0xe5;e[10]=0x3e;e[11]=3;e[16]=47;e[17]=36;e[18]=1;e[19]=4;
    e[20]=A830DpuEnabled((PVOID)a)?0xb5:0xa5;e[21]=7;e[22]=16;e[23]=120;e[24]=2;
    DXGK_COLORIMETRY c=A830Colorimetry();ULONG points[]={c.RedPoint.cx,c.RedPoint.cy,c.GreenPoint.cx,c.GreenPoint.cy,
        c.BluePoint.cx,c.BluePoint.cy,c.WhitePoint.cx,c.WhitePoint.cy};
    for(ULONG i=0;i<8;i++){e[25+i/4]|=(UCHAR)((points[i]&3u)<<(6-(i%4)*2));e[27+i]=(UCHAR)(points[i]>>2);}
    for(ULONG i=38;i<54;i++)e[i]=1;
    for(ULONG i=0;i<RTL_NUMBER_OF(A830RefreshRates);i++) {
        UCHAR *d=e+54+i*18;
        if(i && !A830DpuCanRefresh((PVOID)a)){d[3]=0x10;continue;}
        D3DKMDT_VIDEO_SIGNAL_INFO signal=A830SignalAtRate(a,A830RefreshRates[i]);
        ULONG w=signal.ActiveSize.cx,h=signal.ActiveSize.cy,clock=(ULONG)(signal.PixelRate/10000);
        d[0]=(UCHAR)clock;d[1]=(UCHAR)(clock>>8);
        d[2]=(UCHAR)w;d[3]=80;d[4]=(UCHAR)((w>>8)<<4);d[5]=(UCHAR)h;d[6]=20;d[7]=(UCHAR)((h>>8)<<4);
        d[8]=8;d[9]=16;d[10]=0x22;d[12]=71;d[13]=157;d[17]=0x18;
    }
    ULONG sum=0;for(ULONG i=0;i<127;i++)sum+=e[i];e[127]=(UCHAR)(0u-sum);
}
BOOLEAN A830PathSupport(D3DKMDT_VIDPN_PRESENT_PATH *path,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *args) {
    BOOLEAN changed=FALSE;
    BOOLEAN pivot=args->EnumPivot.VidPnSourceId==path->VidPnSourceId && args->EnumPivot.VidPnTargetId==path->VidPnTargetId;
    if(!(pivot && args->EnumPivotType==D3DKMDT_EPT_SCALING) && path->ContentTransformation.Scaling==D3DKMDT_VPPS_UNPINNED) {
        RtlZeroMemory(&path->ContentTransformation.ScalingSupport,sizeof(path->ContentTransformation.ScalingSupport));
        path->ContentTransformation.ScalingSupport.Identity=1;changed=TRUE;
    }
    if(!(pivot && args->EnumPivotType==D3DKMDT_EPT_ROTATION) && path->ContentTransformation.Rotation==D3DKMDT_VPPR_UNPINNED) {
        RtlZeroMemory(&path->ContentTransformation.RotationSupport,sizeof(path->ContentTransformation.RotationSupport));
        path->ContentTransformation.RotationSupport.Identity=1;path->ContentTransformation.RotationSupport.Offset0=1;changed=TRUE;
        {path->ContentTransformation.RotationSupport.Rotate90=1;path->ContentTransformation.RotationSupport.Rotate180=1;path->ContentTransformation.RotationSupport.Rotate270=1;}
    }
    return changed;
}
NTSTATUS A830DisplayLayout(const DXGK_DISPLAY_INFORMATION *d,SIZE_T *bytes) {
    if(!d->Width || !d->Height || d->Width>16384 || d->Height>16384 || d->Pitch<d->Width*4 ||
        !d->PhysicAddress.QuadPart || (d->ColorFormat!=D3DDDIFMT_A8R8G8B8 && d->ColorFormat!=D3DDDIFMT_X8R8G8B8) ||
        d->Pitch>A830_SEGMENT_BYTES/d->Height)return STATUS_DEVICE_CONFIGURATION_ERROR;
    *bytes=(SIZE_T)d->Pitch*d->Height;return STATUS_SUCCESS;
}
NTSTATUS APIENTRY A830Query(HANDLE adapter,const DXGKARG_QUERYADAPTERINFO *q) {
    A830_ADAPTER *a=adapter;
    if(!q->pOutputData)return STATUS_INVALID_PARAMETER;
    if(q->Type==DXGKQAITYPE_DRIVERCAPS) {
        if(q->OutputDataSize<sizeof(DXGK_DRIVERCAPS))return STATUS_BUFFER_TOO_SMALL;
        DXGK_DRIVERCAPS *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));

        c->HighestAcceptableAddress.QuadPart=0xFFFFFFFFFFF;
        c->MemoryManagementCaps.VirtualAddressingSupported=1;c->MemoryManagementCaps.GpuMmuSupported=1;
        c->MemoryManagementCaps.NonCpuVisiblePrimary=1;
        c->FlipCaps.FlipOnVSyncMmIo=1;c->FlipCaps.FlipIndependent=1;
        c->MaxQueuedFlipOnVSync=1;
        c->SupportDirectFlip=TRUE;
        c->SupportMultiPlaneOverlay=TRUE;c->MaxOverlayPlanes=max(1u,a->DisplayTopology.OverlayCapacity);
        c->MaxQueuedMultiPlaneOverlayFlipVSync=1;
        c->MaxAllocationListSlotId=127;c->SchedulingCaps.MultiEngineAware=1;
        c->SchedulingCaps.PreemptionAware=1;c->SchedulingCaps.CancelCommandAware=1;
        c->GpuEngineTopology.NbAsymetricProcessingNodes=A830_NODE_COUNT;c->WDDMVersion=DXGKDDI_WDDMv3_2;
        c->PreemptionCaps.GraphicsPreemptionGranularity=D3DKMDT_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
        c->PreemptionCaps.ComputePreemptionGranularity=D3DKMDT_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
        c->SupportNonVGA=TRUE;c->SupportPerEngineTDR=TRUE;c->SupportSmoothRotation=TRUE;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_GPUMMUCAPS) {
        if(q->InputDataSize!=sizeof(DXGK_QUERYGPUMMUCAPSIN) || !q->pInputData || ((DXGK_QUERYGPUMMUCAPSIN *)q->pInputData)->PhysicalAdapterIndex ||
           q->OutputDataSize<sizeof(DXGK_GPUMMUCAPS))return STATUS_INVALID_PARAMETER;
        DXGK_GPUMMUCAPS *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));c->ReadOnlyMemorySupported=1;c->NoExecuteMemorySupported=1;
        c->CacheCoherentMemorySupported=1;c->PageTableUpdateRequireAddressSpaceIdle=1;
        c->PageTableUpdateMode=DXGK_PAGETABLEUPDATE_CPU_VIRTUAL;c->VirtualAddressBitCount=39;c->PageTableLevelCount=3;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_PAGETABLELEVELDESC) {
        if(q->InputDataSize!=sizeof(DXGK_QUERYPAGETABLELEVELDESCIN) || !q->pInputData || q->OutputDataSize<sizeof(DXGK_PAGE_TABLE_LEVEL_DESC))return STATUS_INVALID_PARAMETER;
        const DXGK_QUERYPAGETABLELEVELDESCIN *in=q->pInputData;if(in->PhysicalAdapterIndex || in->LevelIndex>2)return STATUS_INVALID_PARAMETER;
        DXGK_PAGE_TABLE_LEVEL_DESC *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));c->PageTableIndexBitCount=9;
        c->PageTableSizeInBytes=c->PageTableAlignmentInBytes=PAGE_SIZE;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_DEVICE_TYPE_CAPS) {
        if(q->OutputDataSize<sizeof(DXGK_DEVICE_TYPE_CAPS))return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(q->pOutputData,sizeof(DXGK_DEVICE_TYPE_CAPS));return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_WDDMDEVICECAPS) {
        if(q->OutputDataSize<sizeof(DXGK_WDDMDEVICECAPS))return STATUS_BUFFER_TOO_SMALL;
        DXGK_WDDMDEVICECAPS *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));c->WDDMVersion=DXGKDDI_WDDMv3_2;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_DIRTYBITTRACKINGCAPS) {
        if(q->OutputDataSize<sizeof(DXGK_DIRTY_BIT_TRACKING_CAPS))return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(q->pOutputData,sizeof(DXGK_DIRTY_BIT_TRACKING_CAPS));return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION) {
        if(q->OutputDataSize<sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION))return STATUS_BUFFER_TOO_SMALL;
        DXGK_DISPLAY_DRIVERCAPS_EXTENSION *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));
        c->VirtualModeSupport=1;
        c->HdrARGB10ScanoutSupport=A830DpuEnabled(a);return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2 || q->Type==DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES) {
        if(q->InputDataSize!=sizeof(DXGK_QAITARGETIN) || !q->pInputData ||
           ((const DXGK_QAITARGETIN *)q->pInputData)->TargetId)return STATUS_INVALID_PARAMETER;
        BOOLEAN integrated=q->Type==DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2;
        ULONG bytes=integrated?sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2):sizeof(DXGK_COLORIMETRY);
        if(q->OutputDataSize<bytes)return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(q->pOutputData,bytes);
        DXGK_COLORIMETRY *color=q->pOutputData;
        if(integrated) {
            DXGK_QUERYINTEGRATEDDISPLAYOUT2 *c=q->pOutputData;color=&c->Colorimetry;
            c->NativeTiming=A830SignalAtRate(a,120);
            c->DisplayTechnology=DXGK_DT_OLED;c->IntendedUsage=DXGK_DU_GENERIC;
            c->DescriptorType=DXGK_DDT_EDID;
            c->LinkCapabilities.WideColorSpace=c->LinkCapabilities.HighColorSpace=c->LinkCapabilities.DynamicColorSpace=A830DpuEnabled(a);
        }
        if(A830DpuEnabled(a))*color=A830Colorimetry();return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_NODEPERFDATA) {
        if(q->InputDataSize!=sizeof(UINT) || !q->pInputData || *(const UINT *)q->pInputData>=A830_NODE_COUNT ||
           q->OutputDataSize<sizeof(DXGK_NODE_PERFDATA))return STATUS_INVALID_PARAMETER;
        GPU *g=&a->Hardware;
        KeWaitForSingleObject(&g->PowerLock,Executive,KernelMode,FALSE,NULL);
        NTSTATUS status=STATUS_DEVICE_NOT_READY;
        if(g->Online && g->PerfCount>1) {
            DXGK_NODE_PERFDATA data={0};
            data.Frequency=(ULONGLONG)g->PerfKhz[g->PerfIndex]*1000;
            data.MaxFrequency=data.MaxFrequencyOC=(ULONGLONG)g->PerfKhz[g->PerfCount-1]*1000;
            RtlCopyMemory(q->pOutputData,&data,sizeof(data));status=STATUS_SUCCESS;
        }
        KeReleaseMutex(&g->PowerLock,FALSE);return status;
    }
    if(q->Type==DXGKQAITYPE_ADAPTERPERFDATA_CAPS || q->Type==DXGKQAITYPE_ADAPTERPERFDATA) {
        if(q->InputDataSize!=sizeof(UINT) || !q->pInputData || *(UINT *)q->pInputData)return STATUS_INVALID_PARAMETER;
        if(q->Type==DXGKQAITYPE_ADAPTERPERFDATA_CAPS) {
            if(q->OutputDataSize<sizeof(DXGK_ADAPTER_PERFDATACAPS))return STATUS_BUFFER_TOO_SMALL;
            DXGK_ADAPTER_PERFDATACAPS *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));c->TemperatureMax=1250;c->TemperatureWarning=990;return STATUS_SUCCESS;
        }
        if(q->OutputDataSize<sizeof(DXGK_ADAPTER_PERFDATA))return STATUS_BUFFER_TOO_SMALL;
        if(!a->Hardware.Thermal)return STATUS_DEVICE_NOT_READY;
        LONG temperature=GpuTemperature(&a->Hardware);
        if(temperature==MINLONG)return STATUS_DEVICE_NOT_READY;
        DXGK_ADAPTER_PERFDATA *d=q->pOutputData;RtlZeroMemory(d,sizeof(*d));
        d->Temperature=(ULONG)max(temperature,0);d->PowerStateOverride=a->Hardware.Powered;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_PHYSICALADAPTERCAPS) {
        if(q->OutputDataSize<sizeof(DXGK_PHYSICALADAPTERCAPS))return STATUS_BUFFER_TOO_SMALL;
        if(q->InputDataSize!=sizeof(DXGK_QUERYPHYSICALADAPTERCAPSIN) || !q->pInputData ||
            ((DXGK_QUERYPHYSICALADAPTERCAPSIN *)q->pInputData)->PhysicalAdapterIndex)return STATUS_INVALID_PARAMETER;
        if(!a->Dxgk.DeviceHandle)return STATUS_DEVICE_NOT_READY;
        DXGK_PHYSICALADAPTERCAPS *c=q->pOutputData;RtlZeroMemory(c,sizeof(*c));c->NumExecutionNodes=A830_NODE_COUNT;
        c->DxgkPhysicalAdapterHandle=a->Dxgk.DeviceHandle;
        c->Flags.GpuMmuSupported=1;c->PagingNodeIndex=1;
        return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_QUERYSEGMENT4) {
        if(q->OutputDataSize<sizeof(DXGK_QUERYSEGMENTOUT4))return STATUS_BUFFER_TOO_SMALL;
        DXGK_QUERYSEGMENTOUT4 *s=q->pOutputData;
        ULONG segments=2;
        if(!s->pSegmentDescriptor){s->NbSegment=segments;return STATUS_SUCCESS;}
        if(s->NbSegment<segments || s->SegmentDescriptorStride<sizeof(DXGK_SEGMENTDESCRIPTOR4))return STATUS_INVALID_PARAMETER;
        DXGK_SEGMENTDESCRIPTOR4 *d=(PVOID)s->pSegmentDescriptor;RtlZeroMemory(d,sizeof(*d));
        d->Flags.CpuVisible=1;d->Flags.DirectFlip=1;
        d->Flags.PopulatedFromSystemMemory=0;
        d->BaseAddress.QuadPart=A830_SEGMENT_ADDRESS;d->CpuTranslatedAddress.QuadPart=a->Memory.Segment.Physical;
        d->Size=A830_SEGMENT_BYTES;d->CommitLimit=A830_SEGMENT_BYTES;
         {
            DXGK_SEGMENTDESCRIPTOR4 *aperture=(PVOID)((PUCHAR)s->pSegmentDescriptor+s->SegmentDescriptorStride);
            RtlZeroMemory(aperture,sizeof(*aperture));aperture->Flags.Aperture=1;
            aperture->Flags.CacheCoherent=1;
            aperture->BaseAddress.QuadPart=A830_SHARED_ADDRESS;
            aperture->Size=aperture->CommitLimit=a->Memory.Shared.Bytes;
        }
        s->NbSegment=segments;s->PagingBufferSegmentId=0;s->PagingBufferSize=A830_DMA_BYTES;s->PagingBufferPrivateDataSize=sizeof(A830_DMA);
        return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_UMDRIVERPRIVATE) {
        if(q->OutputDataSize<sizeof(ULONG))return STATUS_BUFFER_TOO_SMALL;
        if(q->OutputDataSize>=sizeof(A830_ADAPTER_INFO)) {
            A830_ADAPTER_INFO info={A830_ABI_VERSION,(3u)|((ULONG)a->Generation<<16),(ULONG)a->Failed,0x44050001};
            if(a->DisplayTopology.OverlayCapacity==2)info.Flags|=A830_ADAPTER_DUAL_PLANE;
            if(a->DisplayTopology.ScaleAvailable)info.Flags|=A830_ADAPTER_RGB_SCALE;
            if(q->OutputDataSize==sizeof(A830_DISPLAY_TOPOLOGY) ||
               q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,StretchQuality) ||
               q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,ScalerVersion) ||
               q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,AlphaQueries) || q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,OverlayCapacity) ||
               q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,SupportQueries) ||
               q->OutputDataSize==(ULONG)FIELD_OFFSET(A830_DISPLAY_TOPOLOGY,SetPlaneCalls)){
                A830_DISPLAY_TOPOLOGY topology=a->DisplayTopology;topology.Adapter=info;
                RtlCopyMemory(q->pOutputData,&topology,q->OutputDataSize);return STATUS_SUCCESS;
            }
            RtlCopyMemory(q->pOutputData,&info,sizeof(info));return STATUS_SUCCESS;
        }
        *(PULONG)q->pOutputData=A830_ABI_VERSION;return STATUS_SUCCESS;
    }
    if(q->Type==DXGKQAITYPE_GPUVERSION) {
        if(q->OutputDataSize<sizeof(DXGK_GPUVERSION))return STATUS_BUFFER_TOO_SMALL;
        if(q->InputDataSize && (q->InputDataSize!=sizeof(UINT) || !q->pInputData || *(const UINT *)q->pInputData))return STATUS_INVALID_PARAMETER;
        DXGK_GPUVERSION *v=q->pOutputData;RtlZeroMemory(v,sizeof(*v));
        return RtlStringCchCopyW(v->GpuArchitecture,RTL_NUMBER_OF(v->GpuArchitecture),L"Adreno 830");
    }
    return STATUS_NOT_SUPPORTED;
}
NTSTATUS APIENTRY A830StandardAllocation(HANDLE adapter,DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *p) {

    A830_PRIMARY_RESOURCE payload={0};A830_RESOURCE *r=&payload.Resource;
    UINT *pitch=NULL,dataSize=sizeof(*r);
    r->Version=A830_ABI_VERSION;
    if(p->StandardAllocationType==D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE && p->pCreateStagingSurfaceData) {
        D3DKMDT_STAGINGSURFACEDATA *s=p->pCreateStagingSurfaceData;
        r->Width=s->Width;r->Height=s->Height;r->Format=D3DDDIFMT_X8R8G8B8;pitch=&s->Pitch;
    } else if(p->StandardAllocationType==D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE && p->pCreateShadowSurfaceData) {
        D3DKMDT_SHADOWSURFACEDATA *s=p->pCreateShadowSurfaceData;
        r->Width=s->Width;r->Height=s->Height;r->Format=s->Format;pitch=&s->Pitch;
    } else if(p->StandardAllocationType==D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE && p->pCreateSharedPrimarySurfaceData) {
        D3DKMDT_SHAREDPRIMARYSURFACEDATA *s=p->pCreateSharedPrimarySurfaceData;
        if(s->VidPnSourceId)return STATUS_INVALID_PARAMETER;
        r->Width=s->Width;r->Height=s->Height;r->Format=s->Format;
        r->Flags=A830_RESOURCE_PRIMARY;
        r->Rotation=D3DDDI_ROTATION_IDENTITY;
        payload.RefreshRate=s->RefreshRate;
        payload.VidPnSourceId=s->VidPnSourceId;
        dataSize=sizeof(payload);
    } else return STATUS_NOT_SUPPORTED;
    if(adapter &&
        p->StandardAllocationType!=D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE)r->Flags=1;
    if(!A830ScanoutFormat(r->Format))return STATUS_NOT_SUPPORTED;
    ULONGLONG limit=(r->Flags&1)?GPU_BUFFER_LIMIT:A830_SEGMENT_BYTES;
    if(adapter && (r->Flags&1) && ((A830_ADAPTER *)adapter)->Memory.Shared.Bytes<limit)
        limit=((A830_ADAPTER *)adapter)->Memory.Shared.Bytes;
    if(!A830LinearRgbLayout(r,limit))return STATUS_INVALID_PARAMETER;

    if(p->pAllocationPrivateDriverData && p->AllocationPrivateDriverDataSize<dataSize)return STATUS_BUFFER_TOO_SMALL;
    p->AllocationPrivateDriverDataSize=dataSize;p->ResourcePrivateDriverDataSize=0;
    if(p->pAllocationPrivateDriverData){RtlCopyMemory(p->pAllocationPrivateDriverData,&payload,dataSize);if(pitch)*pitch=r->Pitch;}
    return STATUS_SUCCESS;
}
