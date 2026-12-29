 HRESULT Marker(ULONG_PTR value) {
  ComPtr<IMFMediaEvent> event;HRESULT hr=MFCreateMediaEvent(METransformMarker,GUID_NULL,S_OK,nullptr,&event);
  if(SUCCEEDED(hr))hr=event->SetUINT64(MF_EVENT_MFT_CONTEXT,value);
  return FAILED(hr)?hr:events_->QueueEvent(event.Get());
 }
 STDMETHODIMP GetStreamLimits(DWORD *a,DWORD *b,DWORD *c,DWORD *d) override{if(!a||!b||!c||!d)return E_POINTER;*a=*b=*c=*d=1;return S_OK;}
 STDMETHODIMP GetStreamCount(DWORD *a,DWORD *b) override{if(!a||!b)return E_POINTER;*a=*b=1;return S_OK;}
 STDMETHODIMP GetStreamIDs(DWORD,DWORD *,DWORD,DWORD *) override{return E_NOTIMPL;}
 STDMETHODIMP GetInputStreamInfo(DWORD id,MFT_INPUT_STREAM_INFO *info) override{if(id)return MF_E_INVALIDSTREAMNUMBER;if(!info)return E_POINTER;*info={};info->dwFlags=MFT_INPUT_STREAM_WHOLE_SAMPLES|MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER|MFT_INPUT_STREAM_HOLDS_BUFFERS;return S_OK;}
 STDMETHODIMP GetOutputStreamInfo(DWORD id,MFT_OUTPUT_STREAM_INFO *info) override{if(id)return MF_E_INVALIDSTREAMNUMBER;if(!info)return E_POINTER;*info={};info->dwFlags=MFT_OUTPUT_STREAM_WHOLE_SAMPLES|MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER|MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;return S_OK;}
 STDMETHODIMP GetAttributes(IMFAttributes **out) override{return attributes_.CopyTo(out);}
 STDMETHODIMP GetInputStreamAttributes(DWORD id,IMFAttributes **out) override{return id?MF_E_INVALIDSTREAMNUMBER:inputAttributes_.CopyTo(out);}
 STDMETHODIMP GetOutputStreamAttributes(DWORD id,IMFAttributes **out) override{return id?MF_E_INVALIDSTREAMNUMBER:outputAttributes_.CopyTo(out);}
 STDMETHODIMP DeleteInputStream(DWORD) override{return E_NOTIMPL;}
 STDMETHODIMP AddInputStreams(DWORD,DWORD *) override{return E_NOTIMPL;}
 STDMETHODIMP GetInputAvailableType(DWORD id,DWORD index,IMFMediaType **out) override{return Available(id,index,false,out);}
 STDMETHODIMP GetOutputAvailableType(DWORD id,DWORD index,IMFMediaType **out) override{return Available(id,index,true,out);}
 STDMETHODIMP SetInputType(DWORD id,IMFMediaType *type,DWORD flags) override{return SetType(id,type,flags,false);}
 STDMETHODIMP SetOutputType(DWORD id,IMFMediaType *type,DWORD flags) override{return SetType(id,type,flags,true);}
 STDMETHODIMP GetInputCurrentType(DWORD id,IMFMediaType **out) override{std::lock_guard lock(mutex_);return id?MF_E_INVALIDSTREAMNUMBER:input_?input_.CopyTo(out):MF_E_TRANSFORM_TYPE_NOT_SET;}
 STDMETHODIMP GetOutputCurrentType(DWORD id,IMFMediaType **out) override{std::lock_guard lock(mutex_);return id?MF_E_INVALIDSTREAMNUMBER:output_?output_.CopyTo(out):MF_E_TRANSFORM_TYPE_NOT_SET;}
 STDMETHODIMP SetOutputBounds(LONGLONG,LONGLONG) override{return E_NOTIMPL;}
 STDMETHODIMP ProcessEvent(DWORD,IMFMediaEvent *) override{return E_NOTIMPL;}
 STDMETHODIMP GetParameters(DWORD *,DWORD *) override{return E_NOTIMPL;}
 STDMETHODIMP GetEvent(DWORD flags,IMFMediaEvent **event) override{return events_->GetEvent(flags,event);}
 STDMETHODIMP BeginGetEvent(IMFAsyncCallback *callback,IUnknown *state) override{return events_->BeginGetEvent(callback,state);}
 STDMETHODIMP EndGetEvent(IMFAsyncResult *result,IMFMediaEvent **event) override{return events_->EndGetEvent(result,event);}
 STDMETHODIMP QueueEvent(MediaEventType type,REFGUID extended,HRESULT status,const PROPVARIANT *value) override{return events_->QueueEventParamVar(type,extended,status,value);}
 STDMETHODIMP Shutdown() override{std::unique_lock lock(mutex_);if(shutdown_)return MF_E_SHUTDOWN;shutdown_=true;HRESULT hr=Stop(lock);events_->Shutdown();return hr;}
 STDMETHODIMP GetShutdownStatus(MFSHUTDOWN_STATUS *status) override{if(!status)return E_POINTER;std::lock_guard lock(mutex_);if(!shutdown_)return MF_E_INVALIDREQUEST;*status=MFSHUTDOWN_COMPLETED;return S_OK;}
