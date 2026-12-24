#include "adapter.h"

NTSTATUS A830DisplayStart(A830_ADAPTER *a) {
    NTSTATUS status=a->Dxgk.DxgkCbAcquirePostDisplayOwnership(a->Dxgk.DeviceHandle,&a->DisplayInfo);
    if(!NT_SUCCESS(status))return status;
    DXGK_DISPLAY_INFORMATION *d=&a->DisplayInfo;
    status=A830DisplayLayout(d,&a->FramebufferSize);if(!NT_SUCCESS(status))return status;

    a->SourceWidth=d->Width;a->SourceHeight=d->Height;a->SourceFormat=d->ColorFormat;
    InterlockedExchange(&a->HdrEnabled,0);a->ModeHz=a->RefreshRate=120;a->HalfRate=0;
    InterlockedExchange(&a->DisplayBlanked,0);
    a->PanelOn=a->AdapterOn=a->MonitorOn=TRUE;return STATUS_SUCCESS;
}
VOID A830DisplayStop(A830_ADAPTER *a) {
    if(!NT_SUCCESS(A830DpuStop(a)))return;
    a->FramebufferSize=0;
}
static NTSTATUS Interface(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE **v) {
    return a->Dxgk.DxgkCbQueryVidPnInterface(h,DXGK_VIDPN_INTERFACE_VERSION_V2,v);
}
static ULONG SignalRate(A830_ADAPTER *a,const D3DKMDT_VIDEO_SIGNAL_INFO *s) {
    if(s->ActiveSize.cx!=a->DisplayInfo.Width || s->ActiveSize.cy!=a->DisplayInfo.Height || !s->VSyncFreq.Denominator)return 0;
    ULONGLONG n=s->VSyncFreq.Numerator,d=s->VSyncFreq.Denominator;
    for(ULONG i=0;i<(A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u);i++) {
        ULONG hz=A830RefreshRates[i];ULONGLONG expected=hz*d,error=n>expected?n-expected:expected-n;
        if(error*100<=d)return hz;
    }
    return 0;
}
enum { SourceSteps=99, MinWidth=600, MinHeight=1320 };
static ULONG SourcePixels(ULONG native,ULONG minimum,ULONG step) {
    return native-((native-minimum)*step+SourceSteps/2)/SourceSteps;
}
BOOLEAN A830SourceSize(const A830_ADAPTER *a,ULONG w,ULONG h) {
    ULONG width=a->DisplayInfo.Width;
    if(w==width)return h==a->DisplayInfo.Height;
    if(!a->DisplayTopology.ScaleAvailable || w<MinWidth || w>width)return FALSE;
    ULONG span=width-MinWidth,step=((width-w)*SourceSteps+span/2)/span;
    return w==SourcePixels(width,MinWidth,step) && h==SourcePixels(a->DisplayInfo.Height,MinHeight,step);
}
static BOOLEAN SourceModeValid(const A830_ADAPTER *a,const D3DKMDT_VIDPN_SOURCE_MODE *m) {
    if(m->Type!=D3DKMDT_RMT_GRAPHICS)return FALSE;
    const D3DKMDT_GRAPHICS_RENDERING_FORMAT *g=&m->Format.Graphics;
    return A830SourceSize(a,g->PrimSurfSize.cx,g->PrimSurfSize.cy) &&
        g->VisibleRegionSize.cx==g->PrimSurfSize.cx && g->VisibleRegionSize.cy==g->PrimSurfSize.cy &&
        g->Stride>=g->PrimSurfSize.cx*A830PixelBytes(g->PixelFormat) && g->Stride<=A830_SEGMENT_BYTES/g->PrimSurfSize.cy &&
        A830ScanoutFormat(g->PixelFormat);
}
static BOOLEAN PathValid(const A830_ADAPTER *a,const D3DKMDT_VIDPN_PRESENT_PATH *path,BOOLEAN unpinned) {
    return !path->VidPnSourceId && !path->VidPnTargetId &&
        (A830RotationSupported(path->ContentTransformation.Rotation) ||
         (unpinned && path->ContentTransformation.Rotation==D3DKMDT_VPPR_UNPINNED)) &&
        (path->ContentTransformation.Scaling==D3DKMDT_VPPS_IDENTITY ||
         (a->DisplayTopology.ScaleAvailable && path->ContentTransformation.Scaling==D3DKMDT_VPPS_STRETCHED) ||
         (unpinned && path->ContentTransformation.Scaling==D3DKMDT_VPPS_UNPINNED));
}
static NTSTATUS SourceModes(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v) {
    D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
    NTSTATUS acquired=v->pfnAcquireSourceModeSet(h,0,&set,&i);
    if(NT_SUCCESS(acquired)) {
        const D3DKMDT_VIDPN_SOURCE_MODE *pinned=NULL;NTSTATUS pinnedStatus=i->pfnAcquirePinnedModeInfo(set,&pinned);
        if(NT_SUCCESS(pinnedStatus) && pinned) {
            BOOLEAN valid=SourceModeValid(a,pinned);
            i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseSourceModeSet(h,set);
            return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
        }
        v->pfnReleaseSourceModeSet(h,set);
        if(!NT_SUCCESS(pinnedStatus))return pinnedStatus;
    }
    NTSTATUS status=v->pfnCreateNewSourceModeSet(h,0,&set,&i);if(!NT_SUCCESS(status))return status;
    ULONG formats[]={D3DDDIFMT_A8R8G8B8,D3DDDIFMT_A2B10G10R10,D3DDDIFMT_A2R10G10B10,D3DDDIFMT_A16B16G16R16F};
    ULONG count=A830DpuEnabled(a)?RTL_NUMBER_OF(formats):1u;
    ULONG steps=a->DisplayTopology.ScaleAvailable?SourceSteps:0;
    for(ULONG step=0;NT_SUCCESS(status) && step<=steps;step++){
        ULONG w=SourcePixels(a->DisplayInfo.Width,MinWidth,step);
        for(ULONG n=0;NT_SUCCESS(status) && n<count;n++) {
            D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
            m->Type=D3DKMDT_RMT_GRAPHICS;m->Format.Graphics.PrimSurfSize.cx=w;
            m->Format.Graphics.PrimSurfSize.cy=SourcePixels(a->DisplayInfo.Height,MinHeight,step);m->Format.Graphics.VisibleRegionSize=m->Format.Graphics.PrimSurfSize;
            m->Format.Graphics.Stride=(w*A830PixelBytes(formats[n])+255)&~255u;m->Format.Graphics.PixelFormat=formats[n];
            m->Format.Graphics.ColorBasis=D3DKMDT_CB_SCRGB;m->Format.Graphics.PixelValueAccessMode=D3DKMDT_PVAM_DIRECT;
            status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
        }
    }
    if(NT_SUCCESS(status))status=v->pfnAssignSourceModeSet(h,0,set);
    if(!NT_SUCCESS(status))v->pfnReleaseSourceModeSet(h,set);return status;
}
static NTSTATUS TargetModes(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v) {
    D3DKMDT_HVIDPNTARGETMODESET set;const DXGK_VIDPNTARGETMODESET_INTERFACE *i;
    NTSTATUS acquired=v->pfnAcquireTargetModeSet(h,0,&set,&i);
    if(NT_SUCCESS(acquired)) {
        const D3DKMDT_VIDPN_TARGET_MODE *pinned=NULL;NTSTATUS pinnedStatus=i->pfnAcquirePinnedModeInfo(set,&pinned);
        if(NT_SUCCESS(pinnedStatus) && pinned) {
            BOOLEAN valid=SignalRate(a,&pinned->VideoSignalInfo)!=0;
            i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseTargetModeSet(h,set);
            return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
        }
        v->pfnReleaseTargetModeSet(h,set);
        if(!NT_SUCCESS(pinnedStatus))return pinnedStatus;
    }
    NTSTATUS status=v->pfnCreateNewTargetModeSet(h,0,&set,&i);if(!NT_SUCCESS(status))return status;
    ULONG count=A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u;
    for(ULONG n=0;NT_SUCCESS(status) && n<count;n++) {
        D3DKMDT_VIDPN_TARGET_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
        m->VideoSignalInfo=A830SignalAtRate(a,A830RefreshRates[n]);m->Preference=n?D3DKMDT_MP_NOTPREFERRED:D3DKMDT_MP_PREFERRED;
        m->MinimumVSyncFreq=!n && count>1?A830SignalAtRate(a,60).VSyncFreq:
            (D3DDDI_RATIONAL){D3DKMDT_FREQUENCY_NOTSPECIFIED,D3DKMDT_FREQUENCY_NOTSPECIFIED};
        m->WireFormatAndPreference.Rgb=D3DKMDT_BITS_PER_COMPONENT_08|(A830DpuEnabled(a)?D3DKMDT_BITS_PER_COMPONENT_10:0);
        status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
    }
    if(NT_SUCCESS(status))status=v->pfnAssignTargetModeSet(h,0,set);
    if(!NT_SUCCESS(status))v->pfnReleaseTargetModeSet(h,set);return status;
}
static NTSTATUS APIENTRY Supported(HANDLE adapter,DXGKARG_ISSUPPORTEDVIDPN *p) {
    A830_ADAPTER *a=adapter;p->IsVidPnSupported=FALSE;if(!p->hDesiredVidPn){p->IsVidPnSupported=TRUE;return STATUS_SUCCESS;}
    const DXGK_VIDPN_INTERFACE *v;NTSTATUS status=Interface(a,p->hDesiredVidPn,&v);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    status=v->pfnGetTopology(p->hDesiredVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
    SIZE_T count=0;status=t->pfnGetNumPaths(topology,&count);if(!NT_SUCCESS(status))return status;
    if(!count){p->IsVidPnSupported=TRUE;return STATUS_SUCCESS;}if(count!=1)return STATUS_SUCCESS;
    const D3DKMDT_VIDPN_PRESENT_PATH *path;
    status=t->pfnAcquireFirstPathInfo(topology,&path);if(!NT_SUCCESS(status))return status;
    p->IsVidPnSupported=PathValid(a,path,TRUE);

    t->pfnReleasePathInfo(topology,path);return STATUS_SUCCESS;
}
static NTSTATUS CofuncModes(HANDLE adapter,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *p) {
    A830_ADAPTER *a=adapter;const DXGK_VIDPN_INTERFACE *v;
    NTSTATUS status=Interface(a,p->hConstrainingVidPn,&v);if(!NT_SUCCESS(status))return status;
    if(p->EnumPivotType!=D3DKMDT_EPT_VIDPNSOURCE){status=SourceModes(a,p->hConstrainingVidPn,v);}
    if(NT_SUCCESS(status) && p->EnumPivotType!=D3DKMDT_EPT_VIDPNTARGET){status=TargetModes(a,p->hConstrainingVidPn,v);}
    if(NT_SUCCESS(status)) {
        D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
        status=v->pfnGetTopology(p->hConstrainingVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
        const D3DKMDT_VIDPN_PRESENT_PATH *path;
        status=t->pfnAcquireFirstPathInfo(topology,&path);
        if(status==STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET || status==STATUS_GRAPHICS_DATASET_IS_EMPTY)return STATUS_SUCCESS;
        if(!NT_SUCCESS(status))return status;
        D3DKMDT_VIDPN_PRESENT_PATH supported=*path;
        if(A830PathSupport(a->DisplayTopology.ScaleAvailable!=0,&supported,p))status=t->pfnUpdatePathSupportInfo(topology,&supported);
        t->pfnReleasePathInfo(topology,path);
    }
    return status;
}
static NTSTATUS APIENTRY Cofunc(HANDLE adapter,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *p) {
    NTSTATUS status=CofuncModes(adapter,p);return status;
}
static NTSTATUS APIENTRY Recommend(HANDLE adapter,const DXGKARG_RECOMMENDFUNCTIONALVIDPN *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}
static NTSTATUS APIENTRY Commit(HANDLE adapter,const DXGKARG_COMMITVIDPN *p) {
    A830_ADAPTER *a=adapter;if(p->AffectedVidPnSourceId && p->AffectedVidPnSourceId!=D3DDDI_ID_ALL)return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE;
    const DXGK_VIDPN_INTERFACE *v;NTSTATUS status=Interface(a,p->hFunctionalVidPn,&v);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    status=v->pfnGetTopology(p->hFunctionalVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
    SIZE_T count=0;status=t->pfnGetNumPaths(topology,&count);if(!NT_SUCCESS(status))return status;

    if(!count){a->ScanoutPitch=0;return STATUS_SUCCESS;}
    if(count!=1)return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;
    const D3DKMDT_VIDPN_PRESENT_PATH *path=NULL;
    status=t->pfnAcquireFirstPathInfo(topology,&path);if(!NT_SUCCESS(status))return status;
    BOOLEAN valid=PathValid(a,path,FALSE);
    LONG rotation=path->ContentTransformation.Rotation;
    t->pfnReleasePathInfo(topology,path);
    if(!valid)return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;
    D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
    status=v->pfnAcquireSourceModeSet(p->hFunctionalVidPn,0,&set,&i);if(!NT_SUCCESS(status))return status;
    const D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnAcquirePinnedModeInfo(set,&m);
    if(status==STATUS_GRAPHICS_MODE_NOT_PINNED && !m)status=STATUS_SUCCESS;
    if(NT_SUCCESS(status) && m) {
        if(!SourceModeValid(a,m))
            status=STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
        if(NT_SUCCESS(status)){
            a->SourceWidth=m->Format.Graphics.PrimSurfSize.cx;
            a->SourceHeight=m->Format.Graphics.PrimSurfSize.cy;
            a->SourceFormat=m->Format.Graphics.PixelFormat;
        }
        i->pfnReleaseModeInfo(set,m);
    }
    v->pfnReleaseSourceModeSet(p->hFunctionalVidPn,set);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTARGETMODESET target;const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    status=v->pfnAcquireTargetModeSet(p->hFunctionalVidPn,0,&target,&ti);if(!NT_SUCCESS(status))return status;
    const D3DKMDT_VIDPN_TARGET_MODE *tm=NULL;status=ti->pfnAcquirePinnedModeInfo(target,&tm);
    if(NT_SUCCESS(status) && tm) {
        ULONG hz=SignalRate(a,&tm->VideoSignalInfo);
        status=hz?A830DpuSetRefresh(a,hz):STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
        ti->pfnReleaseModeInfo(target,tm);
    } else if(status==STATUS_GRAPHICS_MODE_NOT_PINNED)status=STATUS_SUCCESS;
    v->pfnReleaseTargetModeSet(p->hFunctionalVidPn,target);
    if(NT_SUCCESS(status))InterlockedExchange(&a->PathRotation,rotation);
    return status;
}
static NTSTATUS APIENTRY Timings(HANDLE adapter,DXGKARG_SETTIMINGSFROMVIDPN *p) {
    if(!p->pResultsFlags || p->PathCount>1 || (p->PathCount && !p->pSetTimingPathInfo))return STATUS_INVALID_PARAMETER;
    A830_ADAPTER *a=adapter;DXGK_SET_TIMING_PATH_INFO *path=p->pSetTimingPathInfo;
    if(p->PathCount && path->VidPnTargetId)return STATUS_INVALID_PARAMETER;
    BOOLEAN hdr=a->HdrEnabled!=0;
    if(p->PathCount && path->Input.Active && !path->Input.PreserveInherited) {
        hdr=path->OutputWireColorSpace==D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G2084_P2020;
        if(hdr && !A830DpuEnabled(a))return STATUS_NOT_SUPPORTED;
        if(!hdr && path->OutputWireColorSpace!=D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G22_P709 &&
           path->OutputWireColorSpace!=D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G22_P709_WCG)return STATUS_NOT_SUPPORTED;
        UINT bits=path->SelectedWireFormat.Rgb;
        if((bits!=D3DKMDT_BITS_PER_COMPONENT_08 && (bits!=D3DKMDT_BITS_PER_COMPONENT_10 || !A830DpuEnabled(a))) ||
           (hdr && bits!=D3DKMDT_BITS_PER_COMPONENT_10) ||
           path->SelectedWireFormat.YCbCr444 || path->SelectedWireFormat.YCbCr422 ||
           path->SelectedWireFormat.YCbCr420 || path->SelectedWireFormat.Intensity)return STATUS_NOT_SUPPORTED;
    }
    DXGKARG_COMMITVIDPN commit={0};commit.hFunctionalVidPn=p->hFunctionalVidPn;
    NTSTATUS status=Commit(a,&commit);if(!NT_SUCCESS(status))return status;
    if(p->PathCount){status=A830DisplayPower(a,0,path->Input.Active!=0);if(!NT_SUCCESS(status))return status;}
    if(InterlockedExchange(&a->HdrEnabled,hdr)!=hdr)A830WakeDisplay(a);
    p->pResultsFlags->Value=0;
    if(p->PathCount) {
        path->OutputFlags=0;
        RtlZeroMemory(&path->TargetState,sizeof(path->TargetState));path->TargetState.ConnectionChangeId=1;
        path->TargetState.ConnectionStatus=LinkConfigurationSucceeded;
        path->GlitchCause=DXGK_GLITCH_CAUSE_NONE;path->GlitchEffect=DXGK_GLITCH_EFFECT_SEAMLESS;
        path->GlitchDuration=DXGK_GLITCH_DURATION_NONE;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Colorimetry(HANDLE adapter,UINT target,DXGK_COLORIMETRY color) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(color);return target?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
static NTSTATUS SetAddress(A830_ADAPTER *a,A830_ALLOCATION *allocation,ULONG segment,ULONGLONG address,ULONGLONG presentId) {
    if(!a->FramebufferSize || !a->Memory.Segment.Cpu)return STATUS_INVALID_PARAMETER;
    BOOLEAN dpu=A830DpuEnabled(a);
    if(allocation && (allocation->Resource.Flags&A830_RESOURCE_UBWC))return STATUS_NOT_SUPPORTED;
    ULONG format=allocation?allocation->Resource.Format:a->SourceFormat;
    BOOLEAN firmwareCompatible=format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_X8R8G8B8;
    if(!A830ScanoutFormat(format) || (!dpu && !firmwareCompatible))return STATUS_NOT_SUPPORTED;
    ULONG row=a->SourceWidth*A830PixelBytes(format);
    if(allocation && (allocation->Resource.Pitch<row || allocation->Resource.Width!=a->SourceWidth ||
        allocation->Resource.Height!=a->SourceHeight || allocation->Resource.Size<(SIZE_T)allocation->Resource.Pitch*a->SourceHeight)) {
        return STATUS_INVALID_PARAMETER;
    }
    ULONG pitch=allocation?allocation->Resource.Pitch:(row+255)&~255u;
    SIZE_T bytes=(SIZE_T)pitch*a->SourceHeight;
    ULONGLONG offset=0,physical;
    if(allocation && allocation->Buffer.Mdl) {
        physical=allocation->Buffer.Physical;
    } else {
        allocation=NULL;offset=address;
        if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
        if(segment!=1 || offset>A830_SEGMENT_BYTES || bytes>A830_SEGMENT_BYTES-offset)return STATUS_INVALID_PARAMETER;
        physical=a->Memory.Segment.Physical+offset;
    }
    if(dpu && ((allocation && !allocation->Buffer.Contiguous) ||
       !A830ScanoutFits(physical,pitch,format,a->SourceWidth,a->SourceHeight,
                       allocation?min(allocation->Resource.Size,allocation->Buffer.Size):A830_SEGMENT_BYTES-offset)))
        return STATUS_NOT_SUPPORTED;

    NTSTATUS status;
    if(dpu && !QcomGpuScanoutBusy(a)) {
        if(allocation)InterlockedIncrement(&allocation->ScanoutReferences);
        status=A830DpuQueue(a,physical,pitch,address,format,a->HdrEnabled!=0,presentId,a->SourceWidth,a->SourceHeight);
        if(allocation)InterlockedDecrement(&allocation->ScanoutReferences);
    } else {
        if(!QcomGpuScanoutEnabled(a))return STATUS_DEVICE_NOT_READY;
        if(!dpu)a->ScanoutPitch=pitch;
        status=QcomGpuScanoutQueue(a,allocation,offset,pitch,address,presentId,dpu?physical:0);
    }
    if(NT_SUCCESS(status) && InterlockedExchange(&a->DisplayBlanked,0))A830WakeDisplay(a);
    return status;
}
static NTSTATUS APIENTRY Address(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESS *p) {
    if(p->VidPnSourceId)return STATUS_INVALID_PARAMETER;
    return SetAddress(adapter,p->hAllocation,p->PrimarySegment,(ULONGLONG)p->PrimaryAddress.QuadPart,0);
}
static NTSTATUS APIENTRY OverlayAddress(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY *p) {
    if(p->VidPnSourceId || p->PlaneCount>1 || (p->PlaneCount && (!p->pPlanes || p->pPlanes[0].LayerIndex)))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount || !p->pPlanes[0].Enabled)return STATUS_SUCCESS;
    const DXGK_MULTIPLANE_OVERLAY_PLANE *plane=p->pPlanes;
    return SetAddress(adapter,plane->hAllocation,plane->AllocationSegment,(ULONGLONG)plane->AllocationAddress.QuadPart,0);
}
static NTSTATUS APIENTRY OverlayAddress2(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2 *p) {
    if(p->VidPnSourceId || p->PlaneCount>1 || (p->PlaneCount && (!p->pPlanes || p->pPlanes[0].LayerIndex)))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount || !p->pPlanes[0].Enabled)return STATUS_SUCCESS;
    const DXGK_MULTIPLANE_OVERLAY_PLANE2 *plane=p->pPlanes;
    return SetAddress(adapter,plane->hAllocation,plane->AllocationSegment,(ULONGLONG)plane->AllocationAddress.QuadPart,0);
}
static BOOLEAN PostCompSupported(const A830_ADAPTER *a,const DXGK_MULTIPLANE_OVERLAY_POST_COMPOSITION *pc) {
    if(!pc)return TRUE;
    if(pc->Flags.VerticalFlip || pc->Flags.HorizontalFlip)return FALSE;
    if(pc->Rotation && pc->Rotation!=D3DDDI_ROTATION_IDENTITY)return FALSE;
    if(!pc->SrcRect.left && !pc->SrcRect.top && !pc->SrcRect.right && !pc->SrcRect.bottom &&
       !pc->DstRect.left && !pc->DstRect.top && !pc->DstRect.right && !pc->DstRect.bottom)return TRUE;
    return !pc->SrcRect.left && !pc->SrcRect.top &&
           pc->SrcRect.right==(LONG)a->SourceWidth && pc->SrcRect.bottom==(LONG)a->SourceHeight &&
           !pc->DstRect.left && !pc->DstRect.top &&
           pc->DstRect.right==(LONG)a->DisplayInfo.Width && pc->DstRect.bottom==(LONG)a->DisplayInfo.Height;
}
static BOOLEAN PlaneOrientation(const A830_ADAPTER *a,const A830_RESOURCE *r) {
    ULONG rotation=(ULONG)ReadAcquire(&a->PathRotation);
    ULONG display=(ULONG)ReadAcquire(&a->DisplayRotation);
    if(rotation<=D3DKMDT_VPPR_IDENTITY)rotation=display;
    else if(display && display!=rotation)return FALSE;
    if(rotation==D3DDDI_ROTATION_IDENTITY)return r->Rotation<=D3DDDI_ROTATION_IDENTITY;
    return rotation && (r->Flags&A830_RESOURCE_PRIMARY) && r->Rotation==rotation;
}
static ULONG PlaneCount(const A830_ADAPTER *a) {
    return a->HdrEnabled && a->SourceFormat!=D3DDDIFMT_A16B16G16R16F?1u:max(1u,a->DisplayTopology.OverlayCapacity);
}
static BOOLEAN PlaneColor(const A830_ADAPTER *a,ULONG format,const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *attr,A830_OVERLAY *layout) {
    if(!a->HdrEnabled)return A830PixelBytes(format)==4 &&
        !A830Rgb10(format) &&
        attr->ColorSpaceType==D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    if(format==D3DDDIFMT_A16B16G16R16F)
        return !attr->SDRWhiteLevel && attr->ColorSpaceType==D3DDDI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    if(attr->Blend.Value)return FALSE;
    if(A830Rgb10(format))
        return !attr->SDRWhiteLevel && attr->ColorSpaceType==D3DDDI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    if(attr->ColorSpaceType!=D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 || attr->SDRWhiteLevel>800)return FALSE;
    layout->WhiteLevel=attr->SDRWhiteLevel?attr->SDRWhiteLevel:80;
    return TRUE;
}
static BOOLEAN FullPrimary(const A830_ADAPTER *a,const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *attr) {
    return !(attr->Flags.Value&~4u) && !attr->Blend.Value && (!attr->Rotation || attr->Rotation==D3DDDI_ROTATION_IDENTITY) &&
        !attr->SrcRect.left && !attr->SrcRect.top && attr->SrcRect.right==(LONG)a->DisplayInfo.Width &&
        attr->SrcRect.bottom==(LONG)a->DisplayInfo.Height && RtlEqualMemory(&attr->DstRect,&attr->SrcRect,sizeof(RECT));
}
typedef enum { PlaneSingle,PlaneBase,PlaneTop } PLANE_ROLE;
static BOOLEAN PlaneLayout(const A830_ADAPTER *a,const A830_ALLOCATION *alloc,
    const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *attr,A830_OVERLAY *overlay,PLANE_ROLE role) {
    if(!alloc || alloc->Adapter!=a || !alloc->Buffer.Contiguous)return FALSE;
    const A830_RESOURCE *r=&alloc->Resource;
    if(!A830ScanoutFormat(r->Format) ||
       !A830ScanoutFits(alloc->Buffer.Physical,r->Pitch,r->Format,r->Width,r->Height,min(alloc->Buffer.Size,r->Size)))return FALSE;
    BOOLEAN primary=role!=PlaneTop;
    BOOLEAN native=primary && !(r->Flags&A830_RESOURCE_UBWC) && FullPrimary(a,attr);
    if((!native || role!=PlaneSingle) && (PlaneCount(a)!=2 || !PlaneColor(a,r->Format,attr,overlay)))return FALSE;
    if(native)return r->Width==a->DisplayInfo.Width && r->Height==a->DisplayInfo.Height &&
        (role==PlaneSingle || PlaneOrientation(a,r));
    if(!(r->Flags&A830_RESOURCE_OVERLAY) || (attr->Flags.Value&~4u) || (attr->Blend.Value&~1u) ||
       (ULONG)attr->Rotation>D3DDDI_ROTATION_270 || (primary && !a->DisplayTopology.ScaleAvailable) ||
       (attr->Blend.AlphaBlend && (primary || r->Format==D3DDDIFMT_X8R8G8B8)))return FALSE;
    RECT src=attr->SrcRect,dst=attr->DstRect,clip=attr->ClipRect;
    if(src.left<0 || src.top<0 || src.right<=src.left || src.bottom<=src.top ||
       (ULONG)src.right>r->Width || (ULONG)src.bottom>r->Height)return FALSE;
    ULONG sourceWidth=(ULONG)(src.right-src.left),sourceHeight=(ULONG)(src.bottom-src.top);
    LONG64 width=(LONG64)dst.right-dst.left,height=(LONG64)dst.bottom-dst.top;
    if(r->Flags&A830_RESOURCE_UBWC) {
        if(!a->DisplayTopology.ScaleAvailable || !A830UbwcLayout(r) ||
           (alloc->Buffer.Physical&4095u) || r->Size>alloc->Buffer.Size ||
           r->Size-1>MAXULONG-alloc->Buffer.Physical ||
           sourceWidth!=r->Width || sourceHeight!=r->Height ||
           (attr->Rotation!=D3DDDI_ROTATION_90 && attr->Rotation!=D3DDDI_ROTATION_270))return FALSE;
        overlay->Rotation=(UCHAR)attr->Rotation;
        sourceWidth=r->Height;sourceHeight=r->Width;
    } else if((attr->Rotation && attr->Rotation!=D3DDDI_ROTATION_IDENTITY) || !PlaneOrientation(a,r))return FALSE;
    BOOLEAN scaled=width!=sourceWidth || height!=sourceHeight;
    if(scaled && (!a->DisplayTopology.ScaleAvailable ||
       attr->StretchQuality>DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY_HIGH ||
       sourceWidth>2048u || sourceHeight>4096u ||
       width*A830_OVERLAY_MAX_SCALE<sourceWidth || height*A830_OVERLAY_MAX_SCALE<sourceHeight ||
       width>(LONG64)sourceWidth*A830_OVERLAY_MAX_SCALE || height>(LONG64)sourceHeight*A830_OVERLAY_MAX_SCALE))return FALSE;
    if(!(clip.left || clip.right || clip.top || clip.bottom))clip=dst;
    clip.left=max(0,max(clip.left,dst.left));clip.top=max(0,max(clip.top,dst.top));
    clip.right=min((LONG)a->DisplayInfo.Width,min(clip.right,dst.right));
    clip.bottom=min((LONG)a->DisplayInfo.Height,min(clip.bottom,dst.bottom));
    if(clip.right<=clip.left || clip.bottom<=clip.top)return FALSE;
    if((scaled || overlay->Rotation) && !RtlEqualMemory(&clip,&dst,sizeof(RECT)))return FALSE;
    overlay->Physical=alloc->Buffer.Physical;overlay->Pitch=r->Pitch;overlay->Format=r->Format;
    overlay->Blend=(BOOLEAN)(attr->Blend.AlphaBlend!=0);
    overlay->SourceX=(ULONG)((LONG64)src.left+clip.left-dst.left);overlay->SourceY=(ULONG)((LONG64)src.top+clip.top-dst.top);
    overlay->X=(ULONG)clip.left;overlay->Y=(ULONG)clip.top;
    overlay->Width=(ULONG)(clip.right-clip.left);overlay->Height=(ULONG)(clip.bottom-clip.top);
    overlay->SourceWidth=scaled?sourceWidth:overlay->Width;
    overlay->SourceHeight=scaled?sourceHeight:overlay->Height;
    if(primary && !scaled && (overlay->SourceWidth>2048u || overlay->SourceHeight>4096u))return FALSE;
    return role!=PlaneSingle || (!overlay->X && !overlay->Y &&
        overlay->Width==a->DisplayInfo.Width && overlay->Height==a->DisplayInfo.Height);
}
static NTSTATUS SetPlanes(A830_ADAPTER *a,DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3 *p) {
    A830_PRIMARY_FLIP primary={0};A830_OVERLAY overlay={0};A830_ALLOCATION *allocs[2]={0};
    ULONG baseLayer=(ULONG)ReadAcquire(&a->RequestedBaseLayer);
    if(QcomGpuScanoutBusy(a))return STATUS_RETRY;
    DXGK_MULTIPLANE_OVERLAY_PLANE3 *layers[2]={0};
    for(ULONG i=0;i<p->PlaneCount;i++){
        DXGK_MULTIPLANE_OVERLAY_PLANE3 *plane=p->ppPlanes[i];
        if(!plane || plane->LayerIndex>1 || layers[plane->LayerIndex])return STATUS_INVALID_PARAMETER;
        layers[plane->LayerIndex]=plane;
    }
    if(layers[1]){
        baseLayer=1;
        if(!layers[1]->InputFlags.Enabled && layers[0] &&
           (!layers[0]->InputFlags.Enabled || FullPrimary(a,&layers[0]->PlaneAttributes)))baseLayer=0;
    }
    primary.LayerIndex=baseLayer;
    for(ULONG i=0;i<p->PlaneCount;i++){
        DXGK_MULTIPLANE_OVERLAY_PLANE3 *plane=p->ppPlanes[i];
        ULONG index=plane->LayerIndex!=baseLayer;plane->OutputFlags.Value=0;
        if(index)overlay.PresentId=plane->PresentId;
        else primary.PresentId=plane->PresentId;
        if(!plane->InputFlags.Enabled){
            if(!index){
                primary.Physical=QcomGpuScanoutBlankPhysical(a);
                primary.Pitch=a->DisplayInfo.Pitch;primary.Format=a->DisplayInfo.ColorFormat;
                if(!primary.Physical)return STATUS_DEVICE_NOT_READY;
            }
            continue;
        }
        if(plane->ContextCount!=1 || !plane->ppContextData || !plane->ppContextData[0])return STATUS_INVALID_PARAMETER;
        const DXGK_PRIMARYCONTEXTDATA *data=plane->ppContextData[0];A830_ALLOCATION *alloc=data->hAllocation;
        allocs[index]=alloc;
        PLANE_ROLE role=index?PlaneTop:baseLayer?PlaneBase:PlaneSingle;
        if(!PlaneLayout(a,alloc,&plane->PlaneAttributes,index?&overlay:&primary.Scaled,role))return STATUS_NOT_SUPPORTED;
        if(!index){
            primary.Physical=alloc->Buffer.Physical;primary.Address=(ULONGLONG)data->SegmentAddress.QuadPart;
            primary.Pitch=alloc->Resource.Pitch;primary.Format=alloc->Resource.Format;
        }
    }
    primary.Hdr=a->HdrEnabled!=0;
    for(ULONG i=0;i<2;i++)if(allocs[i])InterlockedIncrement(&allocs[i]->ScanoutReferences);
    NTSTATUS status=A830QueuePlanes(a,layers[baseLayer]?&primary:NULL,layers[!baseLayer]?&overlay:NULL);
    for(ULONG i=0;i<2;i++)if(allocs[i])InterlockedDecrement(&allocs[i]->ScanoutReferences);
    if(NT_SUCCESS(status)){
        InterlockedExchange(&a->VsyncNotificationType,DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2);
        if(InterlockedExchange(&a->DisplayBlanked,0))A830WakeDisplay(a);
    }
    return status;
}
static NTSTATUS FlipPlanes(A830_ADAPTER *a,DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3 *p) {
    p->OutputFlags.Value=0;
    ULONG capacity=max(1u,a->DisplayTopology.OverlayCapacity);
    if(p->VidPnSourceId || p->PlaneCount>capacity || !PostCompSupported(a,p->pPostComposition) ||
        (p->PlaneCount && (!p->ppPlanes || !p->ppPlanes[0])))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount)return STATUS_SUCCESS;
    DXGK_MULTIPLANE_OVERLAY_PLANE3 *plane=p->ppPlanes[0];
    if(plane->LayerIndex>=capacity)return STATUS_INVALID_PARAMETER;
    if(p->PlaneCount>1 || plane->LayerIndex || ReadAcquire(&a->RequestedBaseLayer))return SetPlanes(a,p);
    plane->OutputFlags.Value=0;
    NTSTATUS status;
    if(!plane->InputFlags.Enabled)status=QcomGpuScanoutQueueBlank(a,plane->PresentId);
    else {
        if(!plane->ContextCount || !plane->ppContextData || !plane->ppContextData[0])return STATUS_INVALID_PARAMETER;
        const DXGK_PRIMARYCONTEXTDATA *primary=plane->ppContextData[0];
        status=SetAddress(a,primary->hAllocation,primary->SegmentId,(ULONGLONG)primary->SegmentAddress.QuadPart,plane->PresentId);
    }
    if(NT_SUCCESS(status))InterlockedExchange(&a->VsyncNotificationType,DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2);
    return status;
}
static NTSTATUS APIENTRY OverlayAddress3(HANDLE adapter,DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3 *p) {
    A830_ADAPTER *a=adapter;
    NTSTATUS status=FlipPlanes(a,p);
    LONG half=p->Duration>=10000000u/60;
    if(NT_SUCCESS(status) && InterlockedExchange(&a->HalfRate,half)!=half)
        A830WakeDisplay(a);
    return status;
}
static NTSTATUS APIENTRY OverlayCaps(HANDLE adapter,DXGKARG_GETMULTIPLANEOVERLAYCAPS *p) {
    A830_ADAPTER *a=adapter;if(p->VidPnSourceId)return STATUS_INVALID_PARAMETER;
    p->MaxPlanes=p->MaxRGBPlanes=PlaneCount(a);
    p->MaxYUVPlanes=0;p->OverlayCaps.Value=0;
    BOOLEAN scale=a->DisplayTopology.ScaleAvailable!=0;
    p->OverlayCaps.StretchRGB=scale;
    p->OverlayCaps.BilinearFilter=scale;
    ULONG stretch=scale?0x40000000u:0x3f800000u;
    ULONG shrink=scale?0x3f000000u:0x3f800000u;
    RtlCopyMemory(&p->MaxStretchFactor,&stretch,sizeof(stretch));
    RtlCopyMemory(&p->MaxShrinkFactor,&shrink,sizeof(shrink));
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT *p) {
    UNREFERENCED_PARAMETER(adapter);
    p->Supported=FALSE;p->ReturnInfo.Value=0;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport2(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2 *p) {
    UNREFERENCED_PARAMETER(adapter);
    p->Supported=FALSE;p->ReturnInfo.Value=0;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport3(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT3 *p) {
    A830_ADAPTER *a=adapter;
    p->Supported=FALSE;p->ReturnInfo.Value=0;
    if(a->SourceWidth!=a->DisplayInfo.Width || a->SourceHeight!=a->DisplayInfo.Height ||
       !p->PlaneCount || p->PlaneCount>PlaneCount(a) || !p->ppPlanes || !p->ppPlanes[0] || p->PostCompositionCount>1)return STATUS_SUCCESS;
    if(p->PostCompositionCount==1) {
        if(!p->ppPostComposition || !p->ppPostComposition[0] || p->ppPostComposition[0]->VidPnSourceId ||
           !PostCompSupported(a,&p->ppPostComposition[0]->PostComposition))return STATUS_SUCCESS;
    }
    BOOLEAN vig=FALSE;
    for(ULONG i=0;i<p->PlaneCount;i++) {
        const DXGK_MULTIPLANE_OVERLAY_PLANE_WITH_SOURCE2 *v=p->ppPlanes[i];
        p->ReturnInfo.FailingPlane=i;
        if(!v || v->VidPnSourceId || v->LayerIndex>=p->PlaneCount ||
           (i && v->LayerIndex==p->ppPlanes[0]->LayerIndex))return STATUS_SUCCESS;
        const A830_ALLOCATION *alloc=v->hAllocation;
        const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *attr=&v->PlaneAttributes;
        if(p->PlaneCount==1) {
            p->Supported=FullPrimary(a,attr) && (!alloc || (!(alloc->Resource.Flags&A830_RESOURCE_UBWC) &&
                A830ScanoutFormat(alloc->Resource.Format) && alloc->Resource.Width==a->DisplayInfo.Width &&
                alloc->Resource.Height==a->DisplayInfo.Height));
            return STATUS_SUCCESS;
        }
        A830_OVERLAY layout={0};
        if(!PlaneLayout(a,alloc,attr,&layout,v->LayerIndex?PlaneBase:PlaneTop))
            return STATUS_SUCCESS;
        if(v->LayerIndex?layout.Physical!=0:A830UsesVig(&layout)) {
            if(vig)return STATUS_SUCCESS;
            vig=TRUE;
        }
    }
    p->Supported=TRUE;p->ReturnInfo.Value=0;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Visible(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEVISIBILITY *p) {
    UNREFERENCED_PARAMETER(adapter);
    return p->VidPnSourceId && p->VidPnSourceId!=D3DDDI_ID_ALL?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Update(HANDLE adapter,const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *p) {
    if(p->VidPnPresentPathInfo.VidPnSourceId || p->VidPnPresentPathInfo.VidPnTargetId)return STATUS_INVALID_PARAMETER;
    if(!PathValid(adapter,&p->VidPnPresentPathInfo,FALSE))return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;
    InterlockedExchange(&((A830_ADAPTER *)adapter)->PathRotation,p->VidPnPresentPathInfo.ContentTransformation.Rotation);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY MonitorModes(HANDLE adapter,const DXGKARG_RECOMMENDMONITORMODES *p) {
    A830_ADAPTER *a=adapter;if(p->VideoPresentTargetId)return STATUS_INVALID_PARAMETER;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *i=p->pMonitorSourceModeSetInterface;
    NTSTATUS status=STATUS_SUCCESS;
    ULONG bits=A830DpuEnabled(a)?10u:8u;
    for(ULONG n=0;NT_SUCCESS(status) && n<(A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u);n++) {
        D3DKMDT_MONITOR_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(p->hMonitorSourceModeSet,&m);if(!NT_SUCCESS(status))break;
        m->VideoSignalInfo=A830SignalAtRate(a,A830RefreshRates[n]);m->Origin=D3DKMDT_MCO_DRIVER;
        m->Preference=n?D3DKMDT_MP_NOTPREFERRED:D3DKMDT_MP_PREFERRED;
        m->ColorBasis=D3DKMDT_CB_SRGB;m->ColorCoeffDynamicRanges.FirstChannel=bits;m->ColorCoeffDynamicRanges.SecondChannel=bits;
        m->ColorCoeffDynamicRanges.ThirdChannel=bits;m->ColorCoeffDynamicRanges.FourthChannel=0;
        status=i->pfnAddMode(p->hMonitorSourceModeSet,m);
        if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(p->hMonitorSourceModeSet,m);
        if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
    }
    return status;
}
static NTSTATUS APIENTRY HardwareCaps(HANDLE adapter,DXGKARG_QUERYVIDPNHWCAPABILITY *p) {
    A830_ADAPTER *a=adapter;if(p->SourceId || p->TargetId)return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&p->VidPnHWCaps,sizeof(p->VidPnHWCaps));p->VidPnHWCaps.DriverRotation=TRUE;
    p->VidPnHWCaps.DriverScaling=a->DisplayTopology.ScaleAvailable!=0;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Palette(HANDLE adapter,const DXGKARG_SETPALETTE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_NOT_SUPPORTED;
}
static NTSTATUS APIENTRY PointerPosition(HANDLE adapter,const DXGKARG_SETPOINTERPOSITION *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->VidPnSourceId)return STATUS_INVALID_PARAMETER;
    return p->Flags.Visible?STATUS_NOT_SUPPORTED:STATUS_SUCCESS;
}
static NTSTATUS APIENTRY PointerShape(HANDLE adapter,const DXGKARG_SETPOINTERSHAPE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_NOT_SUPPORTED;
}
static NTSTATUS APIENTRY ScanLine(HANDLE adapter,DXGKARG_GETSCANLINE *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->VidPnTargetId)return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET;
    return STATUS_NOT_SUPPORTED;
}
static NTSTATUS StopOwnership(PVOID context,D3DDDI_VIDEO_PRESENT_TARGET_ID target,DXGK_DISPLAY_INFORMATION *display) {
    A830_ADAPTER *a=context;if(target && target!=D3DDDI_ID_UNINITIALIZED)return STATUS_INVALID_PARAMETER;
    *display=a->DisplayInfo;return A830AdapterStop(a);
}
VOID A830DisplayDdi(DRIVER_INITIALIZATION_DATA *d) {
    d->DxgkDdiSetPalette=Palette;d->DxgkDdiSetPointerPosition=PointerPosition;d->DxgkDdiSetPointerShape=PointerShape;
    d->DxgkDdiGetScanLine=ScanLine;
    d->DxgkDdiIsSupportedVidPn=Supported;d->DxgkDdiRecommendFunctionalVidPn=Recommend;
    d->DxgkDdiEnumVidPnCofuncModality=Cofunc;d->DxgkDdiCommitVidPn=Commit;
    d->DxgkDdiSetTimingsFromVidPn=Timings;d->DxgkDdiSetTargetAdjustedColorimetry=Colorimetry;
    d->DxgkDdiSetVidPnSourceAddress=Address;d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay=OverlayAddress;d->DxgkDdiSetVidPnSourceVisibility=Visible;
    d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay2=OverlayAddress2;d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay3=OverlayAddress3;
    d->DxgkDdiGetMultiPlaneOverlayCaps=OverlayCaps;d->DxgkDdiCheckMultiPlaneOverlaySupport=OverlaySupport;
    d->DxgkDdiCheckMultiPlaneOverlaySupport2=OverlaySupport2;d->DxgkDdiCheckMultiPlaneOverlaySupport3=OverlaySupport3;
    d->DxgkDdiUpdateActiveVidPnPresentPath=Update;d->DxgkDdiRecommendMonitorModes=MonitorModes;
    d->DxgkDdiQueryVidPnHWCapability=HardwareCaps;d->DxgkDdiStopDeviceAndReleasePostDisplayOwnership=StopOwnership;
}
