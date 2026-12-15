#pragma once
#include <array>
#include <cstring>
#include <vector>
#include <cstdint>

class H264Stream {
 struct Bits {
  std::vector<uint8_t> data;unsigned pos=0;
  void Put(uint32_t value,unsigned n){while(n--){if(!(pos%8))data.push_back(0);data.back()|=((value>>n)&1)<<(7-pos%8);pos++;}}
  void Ue(uint32_t value){uint32_t v=value+1;unsigned n=0;for(uint32_t t=v;t>>=1;)n++;Put(0,n);Put(v,n+1);}
  void Se(int value){Ue(value<=0?(uint32_t)(-(int64_t)value*2):(uint32_t)value*2-1);}
  void End(){Put(1,1);while(pos%8)Put(0,1);}
 };
 static void Nal(std::vector<uint8_t> &out,uint8_t type,Bits &bits){
  bits.End();out.insert(out.end(),{0,0,0,1,type});unsigned zeros=0;
  for(uint8_t byte:bits.data){if(zeros==2 && byte<=3){out.push_back(3);zeros=0;}out.push_back(byte);zeros=byte?0:zeros+1;}
 }
 static bool Pps(const uint8_t *data,size_t size,unsigned &id){
  uint8_t rbsp[32]{};size_t bytes=0;unsigned zeros=0;
  for(size_t i=1;i<size && bytes<sizeof(rbsp);i++){uint8_t b=data[i];if(zeros==2 && b==3){zeros=0;continue;}rbsp[bytes++]=b;zeros=b?0:zeros+1;}
  size_t pos=0;
  for(unsigned i=0;i<3;i++){
   unsigned n=0;while(pos<bytes*8 && !((rbsp[pos/8]>>(7-pos%8))&1)){pos++;if(++n>16)return false;}
   if(pos++>=bytes*8 || n>bytes*8-pos)return false;
   unsigned value=(1u<<n)-1,suffix=0;while(n--){suffix=(suffix<<1)|((rbsp[pos/8]>>(7-pos%8))&1);pos++;}
   if(i==2)id=value+suffix;
  }
  return id<=255;
 }
 static void Scaling(Bits &b,const uint8_t *list,unsigned count){int last=8;for(unsigned i=0;i<count;i++){int delta=(list[i]-last+256)%256;if(delta>127)delta-=256;b.Se(delta);last=list[i];}}
public:
 struct Parameters {
  std::array<int,27> fields{};
  DXVA_Qmatrix_H264 matrix{};
  std::vector<uint8_t> encoded;
 };
 static bool Append(std::vector<uint8_t> &out,const DXVA_PicParams_H264 &p,const DXVA_Qmatrix_H264 &q,const uint8_t *data,size_t size,unsigned width,unsigned height,bool first,Parameters &parameters){
  if(!data || !size || (data[0]&0x80) || ((data[0]&31)!=1 && (data[0]&31)!=5) || p.chroma_format_idc!=1 || p.bit_depth_luma_minus8 || p.bit_depth_chroma_minus8 || p.num_slice_groups_minus1 || p.log2_max_frame_num_minus4>12 || p.log2_max_pic_order_cnt_lsb_minus4>12 || p.pic_order_cnt_type>2)return false;
  unsigned id=0;if(!Pps(data,size,id))return false;
  if(first){
   const auto fields=std::to_array<int>({
    (int)width,(int)height,(int)id,p.wFrameWidthInMbsMinus1,p.wFrameHeightInMbsMinus1,
    p.frame_mbs_only_flag,p.MbaffFrameFlag,p.direct_8x8_inference_flag,p.log2_max_frame_num_minus4,
    p.pic_order_cnt_type,p.log2_max_pic_order_cnt_lsb_minus4,p.delta_pic_order_always_zero_flag,p.num_ref_frames,
    p.entropy_coding_mode_flag,p.pic_order_present_flag,p.num_ref_idx_l0_active_minus1,p.num_ref_idx_l1_active_minus1,
    p.weighted_pred_flag,p.weighted_bipred_idc,p.pic_init_qp_minus26,p.pic_init_qs_minus26,p.chroma_qp_index_offset,
    p.deblocking_filter_control_present_flag,p.constrained_intra_pred_flag,p.redundant_pic_cnt_present_flag,
    p.transform_8x8_mode_flag,p.second_chroma_qp_index_offset
   });
   if(parameters.encoded.empty() || parameters.fields!=fields ||
      std::memcmp(parameters.matrix.bScalingLists4x4,q.bScalingLists4x4,sizeof(q.bScalingLists4x4)) ||
      (p.transform_8x8_mode_flag && std::memcmp(parameters.matrix.bScalingLists8x8,q.bScalingLists8x8,sizeof(q.bScalingLists8x8)))){
    size_t start=out.size();
    unsigned cw=(p.wFrameWidthInMbsMinus1+1u)*16,ch=(p.wFrameHeightInMbsMinus1+1u)*16,unit=2*(2-p.frame_mbs_only_flag);
    if(width>cw || height>ch || (cw-width)%2 || (ch-height)%unit)return false;
    Bits s;s.Put(100,8);s.Put(0,8);s.Put(62,8);s.Ue(0);s.Ue(1);s.Ue(0);s.Ue(0);s.Put(0,1);s.Put(0,1);s.Ue(p.log2_max_frame_num_minus4);s.Ue(p.pic_order_cnt_type);
    if(!p.pic_order_cnt_type)s.Ue(p.log2_max_pic_order_cnt_lsb_minus4);
    else if(p.pic_order_cnt_type==1){s.Put(p.delta_pic_order_always_zero_flag,1);s.Se(0);s.Se(0);s.Ue(0);}
    s.Ue(p.num_ref_frames);s.Put(1,1);s.Ue(p.wFrameWidthInMbsMinus1);s.Ue((p.wFrameHeightInMbsMinus1+1u)/(2-p.frame_mbs_only_flag)-1);s.Put(p.frame_mbs_only_flag,1);if(!p.frame_mbs_only_flag)s.Put(p.MbaffFrameFlag,1);s.Put(p.direct_8x8_inference_flag,1);
    bool crop=cw!=width || ch!=height;s.Put(crop,1);if(crop){s.Ue(0);s.Ue((cw-width)/2);s.Ue(0);s.Ue((ch-height)/unit);}s.Put(0,1);Nal(out,0x67,s);
    Bits b;b.Ue(id);b.Ue(0);b.Put(p.entropy_coding_mode_flag,1);b.Put(p.pic_order_present_flag,1);b.Ue(0);b.Ue(p.num_ref_idx_l0_active_minus1);b.Ue(p.num_ref_idx_l1_active_minus1);b.Put(p.weighted_pred_flag,1);b.Put(p.weighted_bipred_idc,2);b.Se(p.pic_init_qp_minus26);b.Se(p.pic_init_qs_minus26);b.Se(p.chroma_qp_index_offset);b.Put(p.deblocking_filter_control_present_flag,1);b.Put(p.constrained_intra_pred_flag,1);b.Put(p.redundant_pic_cnt_present_flag,1);b.Put(p.transform_8x8_mode_flag,1);b.Put(1,1);
    for(unsigned i=0;i<6;i++){b.Put(1,1);Scaling(b,q.bScalingLists4x4[i],16);}if(p.transform_8x8_mode_flag)for(unsigned i=0;i<2;i++){b.Put(1,1);Scaling(b,q.bScalingLists8x8[i],64);}b.Se(p.second_chroma_qp_index_offset);Nal(out,0x68,b);
    if(out.size()-start==parameters.encoded.size() && std::equal(parameters.encoded.begin(),parameters.encoded.end(),out.begin()+start))out.resize(start);
    else parameters.encoded.assign(out.begin()+start,out.end());
    parameters.fields=fields;
    parameters.matrix=q;
   }
  }
  out.insert(out.end(),{0,0,0,1});out.insert(out.end(),data,data+size);return true;
 }
};
