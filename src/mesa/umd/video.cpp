#include "umd.h"

template<class T> struct Unsupported;
template<class R,class... A> struct Unsupported<R (APIENTRY *)(D3D10DDI_HDEVICE,A...)> {
 static R APIENTRY call(D3D10DDI_HDEVICE h,A...) {
   if constexpr(std::is_same_v<R,HRESULT>)return DXGI_ERROR_UNSUPPORTED;
   else {error(dev(h),DXGI_ERROR_UNSUPPORTED);if constexpr(!std::is_void_v<R>)return 0;}
 }
};
#include "decode.h"
struct VideoProcessor {
 RECT source{},destination{},target{};
 D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE input{},output{};
 D3D11_1DDI_VIDEO_COLOR background{};
 D3D11_1DDI_VIDEO_PROCESSOR_ROTATION rotation=D3D11_1DDI_VIDEO_PROCESSOR_ROTATION_IDENTITY;
 D3D11_1DDI_VIDEO_FRAME_FORMAT frame=D3D11_1DDI_VIDEO_FRAME_FORMAT_PROGRESSIVE;
 UINT inputPeak=0,outputPeak=0;
 bool inputPQ=false,outputPQ=false;
 bool background_yuv=false,mirror_x=false,mirror_y=false;
};
struct VideoView { View image,chroma; };
static bool rgb(DXGI_FORMAT f){return f==DXGI_FORMAT_R10G10B10A2_UNORM || f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM;}
static bool rect_valid(const RECT &r,UINT width,UINT height){return r.left>=0 && r.top>=0 && r.right>r.left && r.bottom>r.top && (UINT)r.right<=width && (UINT)r.bottom<=height;}
static RECT full(Resource *r,UINT level){return {0,0,(LONG)std::max(1u,r->width>>level),(LONG)std::max(1u,r->height>>level)};}
static bool video_shader(Device *d) {
 if(d->video_pixel.id)return true;
 static const char source[]=R"(
cbuffer Params : register(b0) { float4 row0,row1,destination,source,flags,input,output,background; };
Texture2D<float4> image : register(t0);
Texture2D<float2> chroma : register(t1);
int2 field_rows(int y,int height) {
 int parity=min((int)input.w-1,height-1);
 int first=((y-parity)>>1)*2+parity;
 return clamp(int2(first,first+2),parity,((height-1-parity)/2)*2+parity);
}
float3 yuv(float3 color,float2 space,bool ten) {
 if(ten) {
   color*=65535.0/64;
   float y=space.x?(color.x-64)/876:color.x/1023;
   float2 uv=(color.yz-512)/(space.x?896:1023);
   if(row1.w>0)return float3(y+1.4746*uv.y,y-0.164553*uv.x-0.571353*uv.y,y+1.8814*uv.x);
   return space.y?float3(y+1.5748*uv.y,y-0.187324*uv.x-0.468124*uv.y,y+1.8556*uv.x):
                  float3(y+1.402*uv.y,y-0.344136*uv.x-0.714136*uv.y,y+1.772*uv.x);
 }
 float y=space.x?(color.x-16.0/255)*255/219:color.x;
 float2 uv=(color.yz-128.0/255)*(space.x?255.0/224:1);
 return space.y?float3(y+1.5748*uv.y,y-0.187324*uv.x-0.468124*uv.y,y+1.8556*uv.x):
                float3(y+1.402*uv.y,y-0.344136*uv.x-0.714136*uv.y,y+1.772*uv.x);
}
float3 color_at(float2 position) {
 float3 color=flags.z?yuv(background.xyz,output.xy,false):background.xyz;
 float2 uv=(position-destination.xy)/destination.zw;
 if(flags.y && all(uv>=0) && all(uv<1)) {
   float2 rotated=float2(dot(float3(uv,1),row0.xyz),dot(float3(uv,1),row1.xyz));
   int2 pixel=int2(source.xy+min(source.zw-1,floor(rotated*source.zw)));
   float4 texel=image.Load(int3(pixel,0));
   if(input.w) {
     int2 rows=field_rows(pixel.y,(int)row0.w);
     texel=lerp(image.Load(int3(pixel.x,rows.x,0)),image.Load(int3(pixel.x,rows.y,0)),saturate((pixel.y-rows.x)*0.5));
   }
   if(flags.x) {
     int2 position=pixel>>1;float2 uv=chroma.Load(int3(position,0));
     if(input.w) {
       int2 rows=field_rows(position.y,(int)row0.w/2);
       uv=lerp(chroma.Load(int3(position.x,rows.x,0)),chroma.Load(int3(position.x,rows.y,0)),saturate((position.y-rows.x)*0.5));
     }
     color=yuv(float3(texel.x,uv),input.xy,flags.x>1);
     if(row1.w>0 && row1.w>output.w) {
       float3 v=pow(saturate(color),32.0/2523);
       float3 nits=10000*pow(max(v-0.8359375,0)/(18.8515625-18.6875*v),16384.0/2610);
       float peak=output.w>0?output.w:100;
       float m=max(nits.r,max(nits.g,nits.b));
       float knee=0.75*peak;
       if(m>knee && row1.w>peak) {
         float t=(m-knee)/(peak-knee);
         nits*=(knee+(peak-knee)*saturate(t/(1+t)*(1+(peak-knee)/(row1.w-knee))))/m;
       }
       if(output.w>0) {
         v=pow(nits/10000,2610.0/16384);
         color=pow((0.8359375+18.8515625*v)/(1+18.6875*v),2523.0/32);
       } else {
         color=float3(dot(nits,float3(1.66049,-0.58764,-0.07285)),dot(nits,float3(-0.12455,1.1329,-0.00835)),dot(nits,float3(-0.01815,-0.10058,1.11873)));
         color=pow(saturate(color/peak),1.0/2.2);
       }
     }
   }
   else color=input.z?(texel.xyz-16.0/255)*255/219:texel.xyz;
 }
 return color;
}
float4 main(float4 position : SV_Position) : SV_Target {
 float3 color=color_at(position.xy);
 if(output.z) {
   if(output.z==2) {
     float2 p=position.xy*2;
     color=(color_at(p+float2(-0.5,-0.5))+color_at(p+float2(0.5,-0.5))+
            color_at(p+float2(-0.5,0.5))+color_at(p+float2(0.5,0.5)))*0.25;
   }
   float2 k=output.y?float2(0.2126,0.0722):float2(0.299,0.114);
   float y=dot(color,float3(k.x,1-k.x-k.y,k.y));
   float2 uv=float2((color.z-y)/(2*(1-k.y)),(color.x-y)/(2*(1-k.x)));
   color=output.z==1?(output.x?y*219/255+16.0/255:y).xxx:
       float3(uv*(output.x?224.0/255:1)+128.0/255,0);
 } else if(flags.w)color=color*219/255+16.0/255;
 return float4(saturate(color),1);
}
)";
 vkd3d_shader_hlsl_source_info hlsl{};hlsl.type=VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;hlsl.profile="ps_4_0";
 vkd3d_shader_compile_info ci{};ci.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;ci.next=&hlsl;ci.source={source,sizeof(source)-1};ci.source_type=VKD3D_SHADER_SOURCE_HLSL;ci.target_type=VKD3D_SHADER_TARGET_DXBC_TPF;ci.log_level=VKD3D_SHADER_LOG_NONE;
 vkd3d_shader_code code{};vkd3d_shader_dxbc_desc desc{};bool okay=false;
 D3D10DDIARG_SIGNATURE_ENTRY in{D3D10_SB_NAME_POSITION,0,15},out{(D3D10_SB_NAME)64,0,15};D3D10DDIARG_STAGE_IO_SIGNATURES io{&in,1,&out,1};
 if(vkd3d_shader_compile(&ci,&code,nullptr)>=0 && vkd3d_shader_parse_dxbc(&code,0,&desc,nullptr)>=0)
   for(size_t i=0;i<desc.section_count;i++)if(desc.sections[i].tag==0x52444853 || desc.sections[i].tag==0x58454853){okay=shader_create(d,&d->video_pixel,(const UINT *)desc.sections[i].data.code,&io,1);break;}
 vkd3d_shader_free_dxbc(&desc);vkd3d_shader_free_shader_code(&code);if(!okay && SUCCEEDED(d->failure))error(d,E_FAIL);return okay;
}
static SIZE_T APIENTRY CalcPrivateVideoProcessorEnumSize(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM *){return sizeof(D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC);}
static HRESULT APIENTRY CreateVideoProcessorEnum(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM *p,D3D11_1DDI_HVIDEOPROCESSORENUM h,D3D11_1DDI_HRTVIDEOPROCESSORENUM) {
 if(p->Desc.InputFrameFormat>D3D11_1DDI_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST)return E_INVALIDARG;
 if(!p->Desc.InputWidth || !p->Desc.InputHeight || !p->Desc.OutputWidth || !p->Desc.OutputHeight)return E_INVALIDARG;
 new(h.pDrvPrivate) D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC(p->Desc);return S_OK;
}
static void APIENTRY DestroyVideoProcessorEnum(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSORENUM){}
static void APIENTRY CheckVideoProcessorFormat(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSORENUM,DXGI_FORMAT f,UINT *caps){*caps=rgb(f)||f==DXGI_FORMAT_NV12?3:f==DXGI_FORMAT_P010?D3D11_1DDI_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT:0;}
static void APIENTRY GetVideoProcessorCaps(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSORENUM,D3D11_1DDI_VIDEO_PROCESSOR_CAPS *p) {
 *p={};p->DeviceCaps=D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_YCbCr_MATRIX_CONVERSION|D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_NOMINAL_RANGE|D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_RGB_RANGE_CONVERSION;
 p->FeatureCaps=D3D11_1DDI_VIDEO_PROCESSOR_FEATURE_CAPS_ROTATION|D3DWDDM2_1DDI_VIDEO_PROCESSOR_FEATURE_CAPS_METADATA_HDR10;p->RateConversionCapsCount=p->MaxInputStreams=p->MaxStreamStates=1;
}
static void APIENTRY GetVideoProcessorRateConversionCaps(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSORENUM,UINT index,D3D11_1DDI_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *p){*p={};if(index)error(dev(h),E_INVALIDARG);else p->ConversionCaps=D3D11_1DDI_VIDEO_PROCESSOR_CONVERSION_CAPS_DEINTERLACE_BOB;}
static SIZE_T APIENTRY CalcPrivateVideoProcessorSize(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSOR *){return sizeof(VideoProcessor);}
static HRESULT APIENTRY CreateVideoProcessor(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSOR *p,D3D11_1DDI_HVIDEOPROCESSOR h,D3D11_1DDI_HRTVIDEOPROCESSOR) {
 if(p->RateConversionCapsIndex)return E_INVALIDARG;new(h.pDrvPrivate) VideoProcessor{};return S_OK;
}
static void APIENTRY DestroyVideoProcessor(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSOR h){object<VideoProcessor>(h)->~VideoProcessor();}
static void APIENTRY VideoProcessorSetOutputTargetRect(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSOR h,BOOL enabled,const RECT *r){object<VideoProcessor>(h)->target=enabled?*r:RECT{};}
static void APIENTRY VideoProcessorSetOutputBackgroundColor(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSOR h,BOOL is_yuv,const D3D11_1DDI_VIDEO_COLOR *color){auto *p=object<VideoProcessor>(h);p->background=*color;p->background_yuv=is_yuv!=FALSE;}
static void APIENTRY VideoProcessorSetOutputColorSpace(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSOR h,const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *s){auto *v=object<VideoProcessor>(h);v->output=*s;v->outputPQ=false;}
static void APIENTRY VideoProcessorSetOutputAlphaFillMode(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,D3D11_1DDI_VIDEO_PROCESSOR_ALPHA_FILL_MODE mode,UINT){if(mode!=D3D11_1DDI_VIDEO_PROCESSOR_ALPHA_FILL_MODE_OPAQUE)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetOutputConstriction(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,BOOL enabled,SIZE){if(enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetOutputStereoMode(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,BOOL enabled){if(enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamFrameFormat(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,D3D11_1DDI_VIDEO_FRAME_FORMAT format){if(stream || format>D3D11_1DDI_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST){error(dev(h),E_INVALIDARG);return;}object<VideoProcessor>(p)->frame=format;}
static void APIENTRY VideoProcessorSetStreamColorSpace(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *s){if(stream){error(dev(h),E_INVALIDARG);return;}auto *v=object<VideoProcessor>(p);v->input=*s;v->inputPQ=false;}
static bool video_color_space(D3DDDI_COLOR_SPACE_TYPE type,D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE &space) {
 space={};
 switch(type) {
 case D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
   return true;
 case D3DDDI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
   space.RGB_Range=1;
   return true;
 case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
   space.Nominal_Range=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
   return true;
 case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
 case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_NONE_P709_X601:
   space.Nominal_Range=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
   return true;
 case D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709:
   space.YCbCr_Matrix=1;
   space.Nominal_Range=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
   return true;
 case D3DDDI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
   space.YCbCr_Matrix=1;
   space.Nominal_Range=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
   return true;
 default:
   return false;
 }
}
static bool pq_input(D3DDDI_COLOR_SPACE_TYPE type) {
 return type==D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020 || type==D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G2084_TOPLEFT_P2020;
}
static void hdr_peak(D3D10DDI_HDEVICE h,UINT &peak,D3DDDI_HDR_METADATA_TYPE type,UINT size,const void *data) {
 if(type==D3DDDI_HDR_METADATA_TYPE_NONE && !size){peak=0;return;}
 if(type!=D3DDDI_HDR_METADATA_TYPE_HDR10){error(dev(h),DXGI_ERROR_UNSUPPORTED);return;}
 if(!data || size!=sizeof(D3DDDI_HDR_METADATA_HDR10)){error(dev(h),E_INVALIDARG);return;}
 auto *m=static_cast<const D3DDDI_HDR_METADATA_HDR10 *>(data);
 peak=std::min(10000u,m->MaxContentLightLevel?UINT(m->MaxContentLightLevel):m->MaxMasteringLuminance);
}
static void APIENTRY VideoProcessorSetOutputColorSpace1(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,D3DDDI_COLOR_SPACE_TYPE type) {
 D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space;
 if(type==D3DDDI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020){
   auto *v=object<VideoProcessor>(p);v->output={};v->outputPQ=true;return;
 }
 if(video_color_space(type,space))VideoProcessorSetOutputColorSpace(h,p,&space);
 else error(dev(h),DXGI_ERROR_UNSUPPORTED);
}
static void APIENTRY VideoProcessorSetStreamColorSpace1(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,D3DDDI_COLOR_SPACE_TYPE type) {
 D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space;
 if(!stream && pq_input(type)){
   auto *v=object<VideoProcessor>(p);v->input={};v->inputPQ=true;return;
 }
 if(video_color_space(type,space))VideoProcessorSetStreamColorSpace(h,p,stream,&space);
 else error(dev(h),DXGI_ERROR_UNSUPPORTED);
}
static bool video_format_color_space(DXGI_FORMAT format,D3DDDI_COLOR_SPACE_TYPE type) {
 D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space;
 if(!video_color_space(type,space))return false;
 return space.Nominal_Range?planar(format):rgb(format);
}
static void APIENTRY CheckVideoProcessorFormatConversion(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSORENUM,D3DWDDM2_0DDI_CHECK_VIDEO_PROCESSOR_FORMAT_CONVERSION *p) {
 bool pq=pq_input(p->InputColorSpace) && p->InputFormat==DXGI_FORMAT_P010;
 if(p->OutputColorSpace==D3DDDI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020){
   p->Supported=pq && p->OutputFormat==DXGI_FORMAT_R10G10B10A2_UNORM;return;
 }
 p->Supported=(rgb(p->OutputFormat)||p->OutputFormat==DXGI_FORMAT_NV12) &&
   (pq || video_format_color_space(p->InputFormat,p->InputColorSpace)) &&
   video_format_color_space(p->OutputFormat,p->OutputColorSpace);
}
static void APIENTRY VideoProcessorSetStreamOutputRate(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,D3D11_1DDI_VIDEO_PROCESSOR_OUTPUT_RATE rate,BOOL,const DXGI_RATIONAL *){if(stream || rate!=D3D11_1DDI_VIDEO_PROCESSOR_OUTPUT_RATE_NORMAL)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamSourceRect(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,BOOL enabled,const RECT *r){if(stream){error(dev(h),E_INVALIDARG);return;}object<VideoProcessor>(p)->source=enabled?*r:RECT{};}
static void APIENTRY VideoProcessorSetStreamDestRect(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,BOOL enabled,const RECT *r){if(stream){error(dev(h),E_INVALIDARG);return;}object<VideoProcessor>(p)->destination=enabled?*r:RECT{};}
static void APIENTRY VideoProcessorSetStreamAlpha(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,BOOL enabled,FLOAT alpha){if(stream || (enabled && alpha!=1))error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamPixelAspectRatio(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,BOOL enabled,const DXGI_RATIONAL *,const DXGI_RATIONAL *){if(stream || enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamLumaKey(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,BOOL enabled,FLOAT,FLOAT){if(stream || enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamStereoFormat(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,BOOL enabled,D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FORMAT,BOOL,BOOL,D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FLIP_MODE,int){if(stream || enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamAutoProcessingMode(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,BOOL){if(stream)error(dev(h),E_INVALIDARG);}
static void APIENTRY VideoProcessorSetStreamFilter(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR,UINT stream,D3D11_1DDI_VIDEO_PROCESSOR_FILTER,BOOL enabled,int){if(stream || enabled)error(dev(h),DXGI_ERROR_UNSUPPORTED);}
static void APIENTRY VideoProcessorSetStreamRotation(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,BOOL enabled,D3D11_1DDI_VIDEO_PROCESSOR_ROTATION rotation){if(stream || rotation>D3D11_1DDI_VIDEO_PROCESSOR_ROTATION_270){error(dev(h),E_INVALIDARG);return;}object<VideoProcessor>(p)->rotation=enabled?rotation:D3D11_1DDI_VIDEO_PROCESSOR_ROTATION_IDENTITY;}
static void APIENTRY VideoProcessorSetStreamMirror(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR handle,UINT stream,BOOL enabled,BOOL horizontal,BOOL vertical) {
 if(stream){error(dev(h),E_INVALIDARG);return;}
 auto *processor=object<VideoProcessor>(handle);
 processor->mirror_x=enabled&&horizontal;
 processor->mirror_y=enabled&&vertical;
}
template<class P,class H> static HRESULT create_view(Device *d,const P *p,H h) {
 Resource *r=res(p->hDrvResource);if(!r || p->MipSlice>=r->levels || p->FirstArraySlice>=r->layers || p->ArraySize!=1 || (!rgb(r->format) && !planar(r->format)))return DXGI_ERROR_UNSUPPORTED;
 auto *v=new(h.pDrvPrivate) View{};v->resource=r;v->format=r->format;v->level=p->MipSlice;v->layer=p->FirstArraySlice;
 return FAILED(d->failure)?d->failure:S_OK;
}
static SIZE_T APIENTRY CalcPrivateVideoProcessorInputViewSize(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSORINPUTVIEW *){return sizeof(VideoView);}
static HRESULT APIENTRY CreateVideoProcessorInputView(D3D10DDI_HDEVICE h,const D3D11_1DDIARG_CREATEVIDEOPROCESSORINPUTVIEW *p,D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW v,D3D11_1DDI_HRTVIDEOPROCESSORINPUTVIEW) {
 if(p->FourCC)return DXGI_ERROR_UNSUPPORTED;auto *input=new(v.pDrvPrivate) VideoView{};HRESULT hr=create_view(dev(h),p,v);
 if(SUCCEEDED(hr) && planar(input->image.format)){bool ten=input->image.format==DXGI_FORMAT_P010;input->image.format=ten?DXGI_FORMAT_R16_UNORM:DXGI_FORMAT_R8_UNORM;input->chroma=input->image;input->chroma.format=ten?DXGI_FORMAT_R16G16_UNORM:DXGI_FORMAT_R8G8_UNORM;}return hr;
}
static void APIENTRY DestroyVideoProcessorInputView(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW v){auto *input=object<VideoView>(v);view_destroy(dev(h),&input->image);view_destroy(dev(h),&input->chroma);input->~VideoView();}
static SIZE_T APIENTRY CalcPrivateVideoProcessorOutputViewSize(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEOPROCESSOROUTPUTVIEW *){return sizeof(VideoView);}
static HRESULT APIENTRY CreateVideoProcessorOutputView(D3D10DDI_HDEVICE h,const D3D11_1DDIARG_CREATEVIDEOPROCESSOROUTPUTVIEW *p,D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW v,D3D11_1DDI_HRTVIDEOPROCESSOROUTPUTVIEW) {
 auto *out=new(v.pDrvPrivate) VideoView{};HRESULT hr=create_view(dev(h),p,v);
 if(SUCCEEDED(hr) && out->image.format==DXGI_FORMAT_NV12){out->image.format=DXGI_FORMAT_R8_UNORM;out->chroma=out->image;out->chroma.format=DXGI_FORMAT_R8G8_UNORM;}return hr;
}
static void APIENTRY DestroyVideoProcessorOutputView(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW v){auto *out=object<VideoView>(v);view_destroy(dev(h),&out->image);view_destroy(dev(h),&out->chroma);out->~VideoView();}
static void APIENTRY VideoProcessorInputViewReadAfterWriteHazard(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW hv,D3D10DDI_HRESOURCE r){auto *v=object<VideoView>(hv);access(dev(h),res(r)->storage,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT,false,v->image.level,1,v->image.layer,1);}
static HRESULT APIENTRY GetContentProtectionCaps(D3D10DDI_HDEVICE,const GUID *,const GUID *,D3D11_1DDI_VIDEO_CONTENT_PROTECTION_CAPS *p){*p={};return S_OK;}
static void APIENTRY GetCaptureHandle(D3D10DDI_HDEVICE h,D3D11_1DDI_GETCAPTUREHANDLEDATA *p) {
 Resource *r=res(p->hResource);p->hAllocation=0;p->DataOffset=p->DataSize=0;
 if(!r || !r->allocation || p->ArrayIndex || r->layers*r->levels!=1 || r->storage.size>UINT_MAX){error(dev(h),E_INVALIDARG);return;}
 p->hAllocation=r->allocation;p->DataSize=(UINT)r->storage.size;
}
static HRESULT APIENTRY VideoProcessorBlt(D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR processor,D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW output,UINT,UINT count,const D3D11_1DDI_VIDEO_PROCESSOR_STREAM *streams) {
 Device *d=dev(h);auto *p=object<VideoProcessor>(processor);auto *out=object<VideoView>(output);auto *dst=&out->image;
 if(count>1 || !dst->resource || (!rgb(dst->resource->format) && dst->resource->format!=DXGI_FORMAT_NV12))return DXGI_ERROR_UNSUPPORTED;
 const auto *stream=count && streams[0].Enable?streams:nullptr;auto *input=stream?object<VideoView>(stream->hInputSurface):nullptr;View *src=input?&input->image:nullptr;
 if(stream && (!src || stream->PastFrames || stream->FutureFrames || src->resource==dst->resource || (!rgb(src->resource->format) && !planar(src->resource->format))))return DXGI_ERROR_UNSUPPORTED;
 RECT target=p->target.right?p->target:full(dst->resource,dst->level),destination=p->destination.right?p->destination:full(dst->resource,dst->level);
 RECT source=src?(p->source.right?p->source:full(src->resource,src->level)):RECT{};
 RECT bounds=full(dst->resource,dst->level);
 if(!rect_valid(target,bounds.right,bounds.bottom) || !rect_valid(destination,bounds.right,bounds.bottom) || (src && !rect_valid(source,std::max(1u,src->resource->width>>src->level),std::max(1u,src->resource->height>>src->level))))return E_INVALIDARG;
 if(!video_shader(d))return d->failure;
 bool nv12=src && planar(src->resource->format);
 if(src && (!view_create(d,src,true,true) || (nv12 && !view_create(d,&input->chroma,true,true))))return d->failure;
 float values[32]{};memcpy(values,blit_matrices[p->rotation],32);
 if(p->outputPQ && (!p->inputPQ || dst->resource->format!=DXGI_FORMAT_R10G10B10A2_UNORM))return DXGI_ERROR_UNSUPPORTED;
 if(src && p->inputPQ){
   if(src->resource->format!=DXGI_FORMAT_P010)return DXGI_ERROR_UNSUPPORTED;
   values[7]=float(p->inputPeak?p->inputPeak:10000);
   if(p->outputPQ)values[27]=float(p->outputPeak?p->outputPeak:10000);
 }
 for(UINT row:{0u,4u}) {
   if(p->mirror_x){values[row+2]+=values[row];values[row]=-values[row];}
   if(p->mirror_y){values[row+2]+=values[row+1];values[row+1]=-values[row+1];}
 }
 values[3]=src?(float)std::max(1u,src->resource->height>>src->level):0.0f;
 values[8]=(float)destination.left;values[9]=(float)destination.top;values[10]=(float)(destination.right-destination.left);values[11]=(float)(destination.bottom-destination.top);
 values[12]=(float)source.left;values[13]=(float)source.top;values[14]=(float)(source.right-source.left);values[15]=(float)(source.bottom-source.top);
 values[16]=nv12?(src->resource->format==DXGI_FORMAT_P010?2.0f:1.0f):0.0f;values[17]=(float)(src!=nullptr);values[18]=(float)p->background_yuv;values[19]=(float)p->output.RGB_Range;
 values[20]=(float)(p->input.Nominal_Range!=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255);values[21]=(float)p->input.YCbCr_Matrix;values[22]=(float)p->input.RGB_Range;
 values[23]=stream && p->frame!=D3D11_1DDI_VIDEO_FRAME_FORMAT_PROGRESSIVE?1.0f+(float)((stream->OutputIndex+(p->frame==D3D11_1DDI_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST))&1):0.0f;
 values[24]=(float)(p->output.Nominal_Range!=D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255);values[25]=(float)p->output.YCbCr_Matrix;memcpy(values+28,&p->background,16);
 if(dst->resource->format!=DXGI_FORMAT_NV12)return blit(d,dst,{src,nv12?&input->chroma:nullptr},&d->video_pixel,values,sizeof(values),target);
 if((target.left|target.top|target.right|target.bottom|destination.left|destination.top|destination.right|destination.bottom)&1)return E_INVALIDARG;
 values[26]=1;HRESULT hr=blit(d,dst,{src,nv12?&input->chroma:nullptr},&d->video_pixel,values,sizeof(values),target);
 if(FAILED(hr))return hr;
 values[26]=2;target={target.left/2,target.top/2,target.right/2,target.bottom/2};
 return blit(d,&out->chroma,{src,nv12?&input->chroma:nullptr},&d->video_pixel,values,sizeof(values),target);
}
static void APIENTRY QueryVideoCapabilities(D3D10DDI_HDEVICE h,D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY query,UINT size,void *data) {
 if(data && query==D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_DECODER_CAPS && size==sizeof(D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_CAPS)){
   auto *caps=static_cast<D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_CAPS *>(data);
   caps->Caps=D3DWDDM2_0DDI_VIDEO_DECODER_CAP_UNSUPPORTED;
   for(const auto &profile:VideoDecode::Profiles){
     if(profile.guid!=caps->DecodeProfile)continue;
     D3D11_1DDI_VIDEO_DECODER_DESC desc{caps->DecodeProfile,caps->SampleWidth,caps->SampleHeight,profile.format};
     if((!caps->pCryptoType || *caps->pCryptoType==GUID_NULL || *caps->pCryptoType==VideoDecode::NoEncrypt) && VideoDecode::Supported(desc))caps->Caps=0;
     break;
   }
 } else if(data && query==D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_DECODER_DOWNSAMPLING && size==sizeof(D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_DOWNSAMPLING)){
   auto *caps=static_cast<D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_DOWNSAMPLING *>(data);
   caps->Supported=caps->RealTime=FALSE;
 } else if(data && query==D3DWDDM2_0DDI_VIDEO_CAPABILITY_QUERY_DECODER_DOWNSAMPLE_OUTPUT_FORMAT && size==sizeof(D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_DOWNSAMPLE_OUTPUT_FORMAT)){
   static_cast<D3DWDDM2_0DDI_VIDEO_CAPABILITY_DECODER_DOWNSAMPLE_OUTPUT_FORMAT *>(data)->Supported=FALSE;
 } else error(dev(h),DXGI_ERROR_UNSUPPORTED);
}
template<class Table> static void video_functions(Table *f) {
 VideoDecode::Functions(f);
 f->pfnCalcPrivateVideoProcessorEnumSize=CalcPrivateVideoProcessorEnumSize;
 f->pfnCreateVideoProcessorEnum=CreateVideoProcessorEnum;
 f->pfnDestroyVideoProcessorEnum=DestroyVideoProcessorEnum;
 f->pfnCheckVideoProcessorFormat=CheckVideoProcessorFormat;
 f->pfnGetVideoProcessorCaps=GetVideoProcessorCaps;
 f->pfnGetVideoProcessorRateConversionCaps=GetVideoProcessorRateConversionCaps;
 f->pfnGetVideoProcessorCustomRate=Unsupported<decltype(f->pfnGetVideoProcessorCustomRate)>::call;
 f->pfnGetVideoProcessorFilterRange=Unsupported<decltype(f->pfnGetVideoProcessorFilterRange)>::call;
 f->pfnCalcPrivateVideoProcessorSize=CalcPrivateVideoProcessorSize;
 f->pfnCreateVideoProcessor=CreateVideoProcessor;
 f->pfnDestroyVideoProcessor=DestroyVideoProcessor;
 f->pfnVideoProcessorSetOutputTargetRect=VideoProcessorSetOutputTargetRect;
 f->pfnVideoProcessorSetOutputBackgroundColor=VideoProcessorSetOutputBackgroundColor;
 f->pfnVideoProcessorSetOutputColorSpace=VideoProcessorSetOutputColorSpace;
 f->pfnVideoProcessorSetOutputAlphaFillMode=VideoProcessorSetOutputAlphaFillMode;
 f->pfnVideoProcessorSetOutputConstriction=VideoProcessorSetOutputConstriction;
 f->pfnVideoProcessorSetOutputStereoMode=VideoProcessorSetOutputStereoMode;
 f->pfnVideoProcessorSetOutputExtension=Unsupported<decltype(f->pfnVideoProcessorSetOutputExtension)>::call;
 f->pfnVideoProcessorGetOutputExtension=Unsupported<decltype(f->pfnVideoProcessorGetOutputExtension)>::call;
 f->pfnVideoProcessorSetStreamFrameFormat=VideoProcessorSetStreamFrameFormat;
 f->pfnVideoProcessorSetStreamColorSpace=VideoProcessorSetStreamColorSpace;
 f->pfnVideoProcessorSetStreamOutputRate=VideoProcessorSetStreamOutputRate;
 f->pfnVideoProcessorSetStreamSourceRect=VideoProcessorSetStreamSourceRect;
 f->pfnVideoProcessorSetStreamDestRect=VideoProcessorSetStreamDestRect;
 f->pfnVideoProcessorSetStreamAlpha=VideoProcessorSetStreamAlpha;
 f->pfnVideoProcessorSetStreamPalette=Unsupported<decltype(f->pfnVideoProcessorSetStreamPalette)>::call;
 f->pfnVideoProcessorSetStreamPixelAspectRatio=VideoProcessorSetStreamPixelAspectRatio;
 f->pfnVideoProcessorSetStreamLumaKey=VideoProcessorSetStreamLumaKey;
 f->pfnVideoProcessorSetStreamStereoFormat=VideoProcessorSetStreamStereoFormat;
 f->pfnVideoProcessorSetStreamAutoProcessingMode=VideoProcessorSetStreamAutoProcessingMode;
 f->pfnVideoProcessorSetStreamFilter=VideoProcessorSetStreamFilter;
 f->pfnVideoProcessorSetStreamExtension=Unsupported<decltype(f->pfnVideoProcessorSetStreamExtension)>::call;
 f->pfnVideoProcessorGetStreamExtension=Unsupported<decltype(f->pfnVideoProcessorGetStreamExtension)>::call;
 f->pfnVideoProcessorBlt=VideoProcessorBlt;
 f->pfnCalcPrivateVideoProcessorInputViewSize=CalcPrivateVideoProcessorInputViewSize;
 f->pfnCreateVideoProcessorInputView=CreateVideoProcessorInputView;
 f->pfnDestroyVideoProcessorInputView=DestroyVideoProcessorInputView;
 f->pfnCalcPrivateVideoProcessorOutputViewSize=CalcPrivateVideoProcessorOutputViewSize;
 f->pfnCreateVideoProcessorOutputView=CreateVideoProcessorOutputView;
 f->pfnDestroyVideoProcessorOutputView=DestroyVideoProcessorOutputView;
 f->pfnVideoProcessorInputViewReadAfterWriteHazard=VideoProcessorInputViewReadAfterWriteHazard;
 f->pfnGetContentProtectionCaps=GetContentProtectionCaps;
 f->pfnGetCryptoKeyExchangeType=Unsupported<decltype(f->pfnGetCryptoKeyExchangeType)>::call;
 f->pfnCalcPrivateCryptoSessionSize=Unsupported<decltype(f->pfnCalcPrivateCryptoSessionSize)>::call;
 f->pfnCreateCryptoSession=Unsupported<decltype(f->pfnCreateCryptoSession)>::call;
 f->pfnDestroyCryptoSession=Unsupported<decltype(f->pfnDestroyCryptoSession)>::call;
 f->pfnGetCertificateSize=Unsupported<decltype(f->pfnGetCertificateSize)>::call;
 f->pfnGetCertificate=Unsupported<decltype(f->pfnGetCertificate)>::call;
 f->pfnNegotiateCryptoSessionKeyExchange=Unsupported<decltype(f->pfnNegotiateCryptoSessionKeyExchange)>::call;
 f->pfnEncryptionBlt=Unsupported<decltype(f->pfnEncryptionBlt)>::call;
 f->pfnDecryptionBlt=Unsupported<decltype(f->pfnDecryptionBlt)>::call;
 f->pfnStartSessionKeyRefresh=Unsupported<decltype(f->pfnStartSessionKeyRefresh)>::call;
 f->pfnFinishSessionKeyRefresh=Unsupported<decltype(f->pfnFinishSessionKeyRefresh)>::call;
 f->pfnGetEncryptionBltKey=Unsupported<decltype(f->pfnGetEncryptionBltKey)>::call;
 f->pfnCalcPrivateAuthenticatedChannelSize=Unsupported<decltype(f->pfnCalcPrivateAuthenticatedChannelSize)>::call;
 f->pfnCreateAuthenticatedChannel=Unsupported<decltype(f->pfnCreateAuthenticatedChannel)>::call;
 f->pfnDestroyAuthenticatedChannel=Unsupported<decltype(f->pfnDestroyAuthenticatedChannel)>::call;
 f->pfnNegotiateAuthenticatedChannelKeyExchange=Unsupported<decltype(f->pfnNegotiateAuthenticatedChannelKeyExchange)>::call;
 f->pfnQueryAuthenticatedChannel=Unsupported<decltype(f->pfnQueryAuthenticatedChannel)>::call;
 f->pfnConfigureAuthenticatedChannel=Unsupported<decltype(f->pfnConfigureAuthenticatedChannel)>::call;
 f->pfnVideoDecoderGetHandle=Unsupported<decltype(f->pfnVideoDecoderGetHandle)>::call;
 f->pfnCryptoSessionGetHandle=Unsupported<decltype(f->pfnCryptoSessionGetHandle)>::call;
 f->pfnVideoProcessorSetStreamRotation=VideoProcessorSetStreamRotation;
 f->pfnGetCaptureHandle=GetCaptureHandle;
 if constexpr(!std::is_same_v<Table,D3D11_1DDI_VIDEODEVICEFUNCS>){
   f->pfnVideoDecoderSubmitBuffers1=VideoDecode::Submit;
   f->pfnQueryVideoCapabilities=QueryVideoCapabilities;
   f->pfnVideoDecoderEnableDownsampling=Unsupported<decltype(f->pfnVideoDecoderEnableDownsampling)>::call;
   f->pfnVideoDecoderUpdateDownsampling=Unsupported<decltype(f->pfnVideoDecoderUpdateDownsampling)>::call;
   f->pfnCheckVideoProcessorFormatConversion=CheckVideoProcessorFormatConversion;
   f->pfnVideoProcessorSetStreamMirror=VideoProcessorSetStreamMirror;
   f->pfnVideoProcessorSetOutputColorSpace1=VideoProcessorSetOutputColorSpace1;
   f->pfnVideoProcessorSetStreamColorSpace1=VideoProcessorSetStreamColorSpace1;
   f->pfnVideoProcessorSetOutputShaderUsage=Unsupported<decltype(f->pfnVideoProcessorSetOutputShaderUsage)>::call;
   f->pfnVideoProcessorGetBehaviorHints=[](D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEOPROCESSOR,UINT,UINT,DXGI_FORMAT,UINT,const D3DWDDM2_0DDI_VIDEO_PROCESSOR_STREAM_BEHAVIOR_HINT *,UINT *hints)->HRESULT{*hints=0;return S_OK;};
   f->pfnGetDataForNewHardwareKey=Unsupported<decltype(f->pfnGetDataForNewHardwareKey)>::call;
   f->pfnCheckCryptoSessionStatus=Unsupported<decltype(f->pfnCheckCryptoSessionStatus)>::call;
   f->pfnGetCryptoSessionPrivateDataSize=Unsupported<decltype(f->pfnGetCryptoSessionPrivateDataSize)>::call;
 }
 if constexpr(std::is_same_v<Table,D3DWDDM2_1DDI_VIDEODEVICEFUNCS>){
   f->pfnVideoProcessorSetOutputHDRMetaData=[](D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,D3DDDI_HDR_METADATA_TYPE t,UINT n,const void *data){hdr_peak(h,object<VideoProcessor>(p)->outputPeak,t,n,data);};
   f->pfnVideoProcessorSetStreamHDRMetaData=[](D3D10DDI_HDEVICE h,D3D11_1DDI_HVIDEOPROCESSOR p,UINT stream,D3DDDI_HDR_METADATA_TYPE t,UINT n,const void *data){if(stream)error(dev(h),E_INVALIDARG);else hdr_peak(h,object<VideoProcessor>(p)->inputPeak,t,n,data);};
 }
}
template<class Output,class Input,class Table>
static HRESULT retrieve_video_table(SIZE_T size,void *input,SIZE_T output_size,void *output,Table *Input::*member){
 if(!input || size!=sizeof(Input) || !output || output_size!=sizeof(Output))return E_INVALIDARG;
 Table *table=static_cast<Input *>(input)->*member;
 if(!table)return E_INVALIDARG;
 video_functions(table);
 *static_cast<Output *>(output)={};
 return S_OK;
}
HRESULT APIENTRY retrieve_video(D3D10DDI_HDEVICE,UINT32 id,SIZE_T size,void *input,SIZE_T output_size,void *output) {
 switch(id){
 case D3D11_1DDI_VIDEO_FUNCTIONS:
   return retrieve_video_table<D3D11_1DDI_VIDEO_OUTPUT>(size,input,output_size,output,&D3D11_1DDI_VIDEO_INPUT::p11VideoDeviceFuncs);
 case D3DWDDM2_0DDI_VIDEO_FUNCTIONS:
   return retrieve_video_table<D3DWDDM2_0DDI_VIDEO_OUTPUT>(size,input,output_size,output,&D3DWDDM2_0DDI_VIDEO_INPUT::pWDDM2_0VideoDeviceFuncs);
 case D3DWDDM2_1DDI_VIDEO_FUNCTIONS:
   return retrieve_video_table<D3DWDDM2_1DDI_VIDEO_OUTPUT>(size,input,output_size,output,&D3DWDDM2_1DDI_VIDEO_INPUT::pWDDM2_1VideoDeviceFuncs);
 default:return E_NOINTERFACE;
 }
}
