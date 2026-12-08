#include "umd.h"

static bool is_so_stats(D3D10DDI_QUERY t,UINT &stream,bool &overflow) {
 overflow=false;stream=0;
 switch(t) {
 case D3D10DDI_QUERY_STREAMOUTPUTSTATS: case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM0: return true;
 case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM1: stream=1; return true;
 case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM2: stream=2; return true;
 case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM3: stream=3; return true;
 case D3D10DDI_QUERY_STREAMOVERFLOWPREDICATE: case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM0: overflow=true; return true;
 case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM1: overflow=true; stream=1; return true;
 case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM2: overflow=true; stream=2; return true;
 case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM3: overflow=true; stream=3; return true;
 default: return false;
 }
}
SIZE_T APIENTRY CalcPrivateQuerySize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEQUERY *){return sizeof(Query);}
void APIENTRY CreateQuery(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEQUERY *p,D3D10DDI_HQUERY hq,D3D10DDI_HRTQUERY) {
 Device *d=dev(h);auto *q=new(hq.pDrvPrivate) Query{};q->type=p->Query;
 UINT stream=0;bool overflow=false;
 if(q->type==D3D10DDI_QUERY_OCCLUSION || q->type==D3D10DDI_QUERY_OCCLUSIONPREDICATE) {
   q->vktype=VK_QUERY_TYPE_OCCLUSION;
   VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};ci.queryType=q->vktype;ci.queryCount=Query::PoolSize;
   check(d,d->vk.CreateQueryPool(d->device,&ci,nullptr,&q->pool));
 } else if(q->type==D3D10DDI_QUERY_TIMESTAMP) {
   q->vktype=VK_QUERY_TYPE_TIMESTAMP;
   VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};ci.queryType=q->vktype;ci.queryCount=1;
   check(d,d->vk.CreateQueryPool(d->device,&ci,nullptr,&q->pool));
 } else if(q->type==D3D10DDI_QUERY_PIPELINESTATS || q->type==D3D11DDI_QUERY_PIPELINESTATS) {
   if(!d->pipeline_stats){error(d,DXGI_ERROR_UNSUPPORTED);return;}
   q->vktype=VK_QUERY_TYPE_PIPELINE_STATISTICS;
   VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};ci.queryType=q->vktype;ci.queryCount=Query::PoolSize;ci.pipelineStatistics=0x7ffu;
   check(d,d->vk.CreateQueryPool(d->device,&ci,nullptr,&q->pool));
 } else if(is_so_stats(q->type,stream,overflow)) {
   if(!d->transform_feedback || !d->xfb_properties.transformFeedbackQueries || stream>=d->xfb_properties.maxTransformFeedbackStreams){error(d,DXGI_ERROR_UNSUPPORTED);return;}
   q->vktype=VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT;q->stream=stream;
   VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};ci.queryType=q->vktype;ci.queryCount=Query::PoolSize;
   check(d,d->vk.CreateQueryPool(d->device,&ci,nullptr,&q->pool));
 } else if(q->type!=D3D10DDI_QUERY_EVENT && q->type!=D3D10DDI_QUERY_TIMESTAMPDISJOINT)error(d,DXGI_ERROR_UNSUPPORTED);
}
void APIENTRY DestroyQuery(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq){Device *d=dev(h);Query *q=object<Query>(hq);if(d->predicate==q)d->predicate=nullptr;if(q->pool){if((d->recording || d->submitted || d->pending.submitted) && begin(d))d->retired_queries.push_back(q->pool);else d->vk.DestroyQueryPool(d->device,q->pool,nullptr);}d->active_queries.erase(std::remove(d->active_queries.begin(),d->active_queries.end(),q),d->active_queries.end());q->~Query();}
void APIENTRY QueryBegin(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq) {
 Device *d=dev(h);Query *q=object<Query>(hq);
 UINT reset=q->initialized?q->count:Query::PoolSize;q->ended=false;
 if(d->predicate==q)d->predicate_resolved=false;
 if(q->pool && q->vktype!=VK_QUERY_TYPE_TIMESTAMP && !q->active)d->active_queries.push_back(q);
 q->active=true;q->count=0;q->serial=0;q->totals={};
 if(q->pool && q->vktype!=VK_QUERY_TYPE_TIMESTAMP) {
   if(!begin(d))return;
   end_pass(d);
   d->vk.CmdPipelineBarrier(d->cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,0,nullptr);
   if(reset)d->vk.CmdResetQueryPool(d->cmd,q->pool,0,reset);
   q->initialized=true;
 }
}
void APIENTRY QueryEnd(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq) {
 Device *d=dev(h);Query *q=object<Query>(hq);
 if(q->active && q->pool)d->active_queries.erase(std::remove(d->active_queries.begin(),d->active_queries.end(),q),d->active_queries.end());
 q->active=false;
 if(!begin(d))return;
 if(q->type==D3D10DDI_QUERY_TIMESTAMP && q->pool) {
   end_pass(d);
   d->vk.CmdResetQueryPool(d->cmd,q->pool,0,1);
   d->vk.CmdWriteTimestamp(d->cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,q->pool,0);
   q->count=1;q->initialized=true;
 }
 q->serial=d->next_submit;q->ended=true;
 if(d->predicate==q)d->predicate_resolved=false;
}
static bool pipeline_statistics(const Query *q) {
 return q->vktype==VK_QUERY_TYPE_PIPELINE_STATISTICS;
}
static bool read_query_samples(Device *d,const Query *q,std::array<UINT64,11> &totals,VkQueryResultFlags flags) {
 if(!q->count)return true;
 const UINT words=pipeline_statistics(q)?11:q->vktype==VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT?2:1;
 const VkDeviceSize stride=words*sizeof(UINT64);
 std::vector<UINT64> samples((size_t)q->count*words);
 VkResult result=d->vk.GetQueryPoolResults(d->device,q->pool,0,q->count,q->count*stride,samples.data(),stride,VK_QUERY_RESULT_64_BIT|flags);
 if(result==VK_NOT_READY){d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return false;}
 if(!check(d,result))return false;
 for(UINT i=0;i<q->count;i++)for(UINT k=0;k<words;k++)totals[k]+=samples[i*words+k];
 return true;
}
bool prepare_queries(Device *d,bool compute) {
 for(Query *q:d->active_queries) {
   if((compute && !pipeline_statistics(q)) || q->count!=Query::PoolSize)continue;
   if(!wait_for(d,q->serial,true) || !read_query_samples(d,q,q->totals,VK_QUERY_RESULT_WAIT_BIT) || !begin(d))return false;
   end_pass(d);
   d->vk.CmdResetQueryPool(d->cmd,q->pool,0,Query::PoolSize);
   q->count=0;
 }
 return true;
}
void APIENTRY QueryGetData(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq,void *data,UINT bytes,UINT flags) {
 Device *d=dev(h);Query *q=object<Query>(hq);if(!q->ended){d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
 if(q->serial==d->next_submit && !(flags&D3D10_DDI_GET_DATA_DO_NOT_FLUSH) && !flush(d))return;
 if(!ready(d,q->serial)){if(SUCCEEDED(d->failure))d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
 if(!data || !bytes)return;
 UINT stream=0;bool overflow=false;
 if(q->type==D3D10DDI_QUERY_EVENT){if(bytes>=sizeof(BOOL))*(BOOL *)data=TRUE;}
 else if(q->type==D3D10DDI_QUERY_TIMESTAMPDISJOINT) {
   if(bytes>=sizeof(D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT)) {
     auto *v=(D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT *)data;
     v->Frequency=d->properties.limits.timestampPeriod>0?(UINT64)(1000000000.0/d->properties.limits.timestampPeriod):1000000000ull;
     v->Disjoint=FALSE;
   }
 } else if(q->type==D3D10DDI_QUERY_TIMESTAMP && q->pool) {
   uint64_t ts=0;
   VkResult result=d->vk.GetQueryPoolResults(d->device,q->pool,0,1,sizeof(ts),&ts,sizeof(ts),VK_QUERY_RESULT_64_BIT);
   if(result==VK_NOT_READY){d->errors.pfnSetErrorCb(d->core,DXGI_DDI_ERR_WASSTILLDRAWING);return;}
   if(!check(d,result))return;
   if(bytes>=sizeof(UINT64))*(UINT64 *)data=ts;
 } else if(q->pool) {
   auto totals=q->totals;
   if(!read_query_samples(d,q,totals,0))return;
   if(pipeline_statistics(q))memcpy(data,totals.data(),std::min<UINT>(bytes,sizeof(totals)));
   else if(is_so_stats(q->type,stream,overflow)) {
     D3D10_DDI_QUERY_DATA_SO_STATISTICS stats{totals[0],totals[1]};
     if(overflow){if(bytes>=sizeof(BOOL))*(BOOL *)data=stats.PrimitivesStorageNeeded>stats.NumPrimitivesWritten;}
     else if(bytes>=sizeof(stats))*(D3D10_DDI_QUERY_DATA_SO_STATISTICS *)data=stats;
   } else if(q->type==D3D10DDI_QUERY_OCCLUSIONPREDICATE){if(bytes>=sizeof(BOOL))*(BOOL *)data=totals[0]!=0;}
   else if(bytes>=sizeof(UINT64))*(UINT64 *)data=totals[0];
 }
}
void APIENTRY SetPredication(D3D10DDI_HDEVICE h,D3D10DDI_HQUERY hq,BOOL value) {
 Device *d=dev(h);
 d->predicate=object<Query>(hq);
 d->predicate_value=value!=FALSE;
 d->predicate_resolved=false;
}
bool predicate_allows(Device *d) {
 const Query *q=d->predicate;
 if(!q || !q->ended)return true;
 if(d->predicate_resolved)return d->predicate_pass;
 auto totals=q->totals;
 if(q->pool && q->count) {
   if(!wait_for(d,q->serial,true) || !read_query_samples(d,q,totals,VK_QUERY_RESULT_WAIT_BIT))return false;
 }
 const bool result=q->vktype==VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT?totals[1]>totals[0]:totals[0]!=0;
 d->predicate_pass=result!=d->predicate_value;
 d->predicate_resolved=true;
 return d->predicate_pass;
}
void APIENTRY CheckCounterInfo(D3D10DDI_HDEVICE,D3D10DDI_COUNTER_INFO *p){memset(p,0,sizeof(*p));}
void APIENTRY CheckCounter(D3D10DDI_HDEVICE h,D3D10DDI_QUERY,D3D10DDI_COUNTER_TYPE *,UINT *,LPSTR,UINT *,LPSTR,UINT *,LPSTR,UINT *){dev(h)->errors.pfnSetErrorCb(dev(h)->core,E_INVALIDARG);}
