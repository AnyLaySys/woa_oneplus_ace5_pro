#pragma once

template<class R,class F>
static HRESULT allocations(UINT count,const DXGI_DDI_HRESOURCE *resources,R *results,F submit) {
 if(!count || !resources)return E_INVALIDARG;
 auto *list=(D3DKMT_HANDLE *)calloc(count,sizeof(D3DKMT_HANDLE));
 if(!list)return E_OUTOFMEMORY;
 UINT n=0;
 HRESULT hr=S_OK;
 for(UINT i=0;i<count;i++) {
   if(!resources[i]){hr=E_INVALIDARG;break;}
   auto a=allocation(resources[i]);
   if(a)list[n++]=a;
 }
 if(SUCCEEDED(hr) && n)hr=submit(n,list);
 if(SUCCEEDED(hr) && results && n<count)
   for(UINT i=count;i--;)results[i]=allocation(resources[i])?results[--n]:R{};
 free(list);
 return hr;
}
HRESULT APIENTRY _SetResourcePriority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *p) {
 auto a=allocation(p->hResource);
 auto cb=callbacks(p->hDevice).pfnSetPriorityCb;
 if(!a)return pinned_priority(p->hResource,p->Priority);
 if(!cb)return DXGI_ERROR_UNSUPPORTED;
 D3DDDICB_SETPRIORITY args{nullptr,1,&a,&p->Priority};
 return cb(runtime(p->hDevice),&args);
}
static HRESULT APIENTRY _OfferResources(DXGI_DDI_ARG_OFFERRESOURCES *p) {
 auto cb=callbacks(p->hDevice).pfnOfferAllocationsCb;
 if(!cb)return DXGI_ERROR_UNSUPPORTED;
 return allocations(p->Resources,p->pResources,(BOOL *)nullptr,[&](UINT count,D3DKMT_HANDLE *list){
   D3DDDICB_OFFERALLOCATIONS args{nullptr,list,count,p->Priority};
   return cb(runtime(p->hDevice),&args);
 });
}
static HRESULT APIENTRY _ReclaimResources(DXGI_DDI_ARG_RECLAIMRESOURCES *p) {
 auto cb=callbacks(p->hDevice).pfnReclaimAllocations2Cb;
 auto queue=paging(p->hDevice);
 if(!cb || !queue)return DXGI_ERROR_UNSUPPORTED;
 return allocations(p->Resources,p->pResources,p->pDiscarded,[&](UINT count,D3DKMT_HANDLE *list){
   D3DDDICB_RECLAIMALLOCATIONS2 args{queue,count,nullptr,list,p->pDiscarded};
   HRESULT hr=cb(runtime(p->hDevice),&args);
   return paging_result((Device *)p->hDevice,hr,args.PagingFenceValue);
 });
}
HRESULT APIENTRY _QueryResourceResidency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *p) {
 auto cb=callbacks(p->hDevice).pfnQueryResidencyCb;
 if(!cb)return DXGI_ERROR_UNSUPPORTED;
 for(SIZE_T i=0;i<p->Resources;i++) {
   auto a=allocation(p->pResources[i]);
   if(!a){
     if(!pinned(p->pResources[i]))return DXGI_ERROR_UNSUPPORTED;
     p->pStatus[i]=DXGI_DDI_RESIDENCY_FULLY_RESIDENT;
     continue;
   }
   D3DDDI_RESIDENCYSTATUS status{};
   D3DDDICB_QUERYRESIDENCY q{nullptr,1,&a,&status};
   HRESULT hr=cb(runtime(p->hDevice),&q);
   if(FAILED(hr))return hr;
   p->pStatus[i]=static_cast<DXGI_DDI_RESIDENCY>(status);
 }
 return S_OK;
}
static HRESULT APIENTRY CheckPresentDur(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *p) {
 p->ClosestSmallerDuration=p->ClosestLargerDuration=0;
 return S_OK;
}
static HRESULT APIENTRY CheckMpoColor(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYCOLORSPACESUPPORT *p) {
 p->Supported=!p->VidPnSourceId && p->ColorSpace==D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 &&
   (p->Format==DXGI_FORMAT_B8G8R8A8_UNORM || p->Format==DXGI_FORMAT_R8G8B8A8_UNORM || p->Format==DXGI_FORMAT_R10G10B10A2_UNORM);
 return S_OK;
}
