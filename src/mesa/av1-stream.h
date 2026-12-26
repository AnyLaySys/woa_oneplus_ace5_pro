#pragma once
#include <bit>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace Av1Stream {
using Bytes=std::vector<uint8_t>;
struct Writer {
 Bytes data;
 unsigned pos=0;
 void put(unsigned value,unsigned bits=1){
  while(bits){
   if(!pos)data.push_back(0);
   data.back()|=((value>>--bits)&1)<<(7-pos);
   pos=(pos+1)&7;
  }
 }
 void ns(unsigned n,unsigned value){
  if(n<=1)return;
  unsigned w=std::bit_width(n),m=(1u<<w)-n;
  if(value<m)put(value,w-1);
  else put(value+m,w);
 }
 void signedSubexp(int ref,int value,int limit){
  unsigned n=2*limit+1,r=ref+limit,x=value+limit;
  if(r*2>n-1){r=n-1-r;x=n-1-x;}
  unsigned v=x>2*r?x:x>=r?2*(x-r):2*(r-x)-1;
  unsigned offset=0;
  for(unsigned i=0;;i++){
   unsigned b=i?i+2:3,step=1u<<b;
   if(n<=offset+3*step){ns(n-offset,v-offset);break;}
   if(v<offset+step){put(0);put(v-offset,b);break;}
   put(1);offset+=step;
  }
 }
 void delta(int v){put(v!=0);if(v)put(v,7);}
 void obu(Bytes &out,unsigned type){
  out.push_back(uint8_t(type*8+2));
  size_t n=data.size();
  do{out.push_back(uint8_t((n&127)|(n>=128?128:0)));n>>=7;}while(n);
  out.insert(out.end(),data.begin(),data.end());
 }
};
struct Slot {
 unsigned texture=255,hint=0;
 uint64_t age=0;
 int gm[7][6]{};
};
struct State {
 Slot slots[8]{};
 uint64_t serial=0;
 unsigned hints=0,anchorSpan=0,previousLeaf=255;
 bool disposableLeaves=false;
 uint64_t previousGolden=0,golden=0;
 static void sequence(Bytes &out,const DXVA_PicParams_AV1 &p){
  Writer b;
  auto &c=p.coding;
  b.put(0,12);b.put(0,12);b.put(16,5);b.put(0);
  b.put(15,4);b.put(15,4);b.put(p.width-1,16);b.put(p.height-1,16);
  b.put(0);b.put(c.use_128x128_superblock);b.put(c.filter_intra);b.put(c.intra_edge_filter);
  b.put(c.interintra_compound);b.put(c.masked_compound);b.put(1);b.put(c.dual_filter);
  b.put(p.order_hint_bits!=0);
  if(p.order_hint_bits){b.put(c.jnt_comp);b.put(c.enable_ref_frame_mvs);}
  b.put(1);b.put(1);
  if(p.order_hint_bits)b.put(p.order_hint_bits-1,3);
  b.put(0);b.put(c.cdef);b.put(c.restoration);
  b.put(p.bitdepth==10);b.put(0);b.put(0);b.put(0);b.put(0,2);b.put(1);b.put(c.film_grain);
  b.put(1);b.obu(out,1);
 }
 static bool tileInfo(Writer &b,const DXVA_PicParams_AV1 &p){
  auto &t=p.tiles;
  unsigned sb=p.coding.use_128x128_superblock?128:64;
  unsigned cols=(p.width+sb-1)/sb,rows=(p.height+sb-1)/sb;
  unsigned maxWidth=4096/sb,maxArea=4096*2304/(sb*sb);
  unsigned minLog=0;
  while((maxWidth<<minLog)<cols || (maxArea<<minLog)<cols*rows)minLog++;
  // Uniform AV1 grids have different height constraints from explicit tiles.
  // Recover the spacing flag from the DXVA superblock extents.
  unsigned minCols=0;
  while((maxWidth<<minCols)<cols)minCols++;
  unsigned maxCols=std::bit_width(std::min(cols,64u)-1);
  unsigned maxRows=std::bit_width(std::min(rows,64u)-1);
  unsigned lc=std::bit_width(unsigned(t.cols-1)),lr=std::bit_width(unsigned(t.rows-1));
  auto uniform=[](auto &sizes,unsigned count,unsigned total,unsigned log){
   unsigned step=(total+(1u<<log)-1)>>log;
   if(!step || (total+step-1)/step!=count)return false;
   for(unsigned i=0;i<count;i++)if(sizes[i]!=std::min(step,total-step*i))return false;
   return true;
  };
  if(lc>=minCols && lc<=maxCols && lr<=maxRows && lc+lr>=minLog &&
     uniform(t.widths,t.cols,cols,lc) && uniform(t.heights,t.rows,rows,lr)){
   b.put(1);
   for(unsigned i=minCols;i<lc;i++)b.put(1);
   if(lc<maxCols)b.put(0);
   for(unsigned i=minLog>lc?minLog-lc:0;i<lr;i++)b.put(1);
   if(lr<maxRows)b.put(0);
  }else{
  b.put(0);
  unsigned x=0,y=0,widest=0;
  for(unsigned i=0;i<t.cols;i++){
   unsigned w=t.widths[i],m=std::min(cols-x,maxWidth);
   if(!w||w>m)return false;
   b.ns(m,w-1);widest=std::max(widest,w);x+=w;
  }
  if(x!=cols)return false;
  unsigned maxHeight=std::max(1u,(minLog?(cols*rows>>(minLog+1)):cols*rows)/widest);
  for(unsigned i=0;i<t.rows;i++){
   unsigned h=t.heights[i],m=std::min(rows-y,maxHeight);
   if(!h||h>m)return false;
   b.ns(m,h-1);y+=h;
  }
  if(y!=rows)return false;
  }
  if(t.cols*t.rows>1){
   b.put(t.context_update_id,std::bit_width(unsigned(t.cols-1))+std::bit_width(unsigned(t.rows-1)));
   b.put(3,2);
  }
  return true;
 }
 static bool filters(Writer &b,const DXVA_PicParams_AV1 &p){
  auto &c=p.coding;auto &q=p.quantization;auto &f=p.loop_filter;auto &s=p.segmentation;
  b.put(q.base_qindex,8);b.delta(q.y_dc_delta_q);
  bool diff=q.u_dc_delta_q!=q.v_dc_delta_q || q.u_ac_delta_q!=q.v_ac_delta_q;
  b.put(diff);b.delta(q.u_dc_delta_q);b.delta(q.u_ac_delta_q);
  if(diff){b.delta(q.v_dc_delta_q);b.delta(q.v_ac_delta_q);}
  b.put(q.qm_y!=255);
  if(q.qm_y!=255){b.put(q.qm_y,4);b.put(q.qm_u,4);b.put(q.qm_v,4);}
  b.put(s.enabled);
  if(s.enabled){
   if(p.primary_ref_frame!=7 && p.format.frame_type==1){
    b.put(s.update_map);if(s.update_map)b.put(s.temporal_update);b.put(s.update_data);
   }
   if(s.update_data || p.primary_ref_frame==7 || p.format.frame_type!=1){
    constexpr unsigned bits[]={9,7,7,7,7,3,0,0};
    for(int i=0;i<8;i++)for(int j=0;j<8;j++){
     bool on=(s.feature_mask[i].mask>>j)&1;b.put(on);if(on)b.put(s.feature_data[i][j],bits[j]);
    }
   }
  }
  if(q.base_qindex)b.put(q.delta_q_present);
  if(q.delta_q_present){
   b.put(q.delta_q_res,2);
   if(!c.intrabc)b.put(f.delta_lf_present);
   if(f.delta_lf_present){b.put(f.delta_lf_res,2);b.put(f.delta_lf_multi);}
  }
  bool lossless=!q.y_dc_delta_q && !q.u_dc_delta_q && !q.v_dc_delta_q && !q.u_ac_delta_q && !q.v_ac_delta_q;
  for(int i=0;i<8;i++)if(q.base_qindex+(s.enabled && s.feature_mask[i].alt_q?s.feature_data[i][0]:0)>0)lossless=false;
  if(!lossless && !c.intrabc){
   b.put(f.filter_level[0],6);b.put(f.filter_level[1],6);
   if(f.filter_level[0]||f.filter_level[1]){b.put(f.filter_level_u,6);b.put(f.filter_level_v,6);}
   b.put(f.sharpness_level,3);b.put(f.mode_ref_delta_enabled);
   if(f.mode_ref_delta_enabled){
    b.put(f.mode_ref_delta_update);
    if(f.mode_ref_delta_update){
     for(auto v:f.ref_deltas){b.put(1);b.put(v,7);}
     for(auto v:f.mode_deltas){b.put(1);b.put(v,7);}
    }
   }
   if(c.cdef){
    b.put(p.cdef.damping,2);b.put(p.cdef.bits,2);
    for(int i=0;i<(1<<p.cdef.bits);i++){
     b.put(p.cdef.y_strengths[i].primary,4);b.put(p.cdef.y_strengths[i].secondary,2);
     b.put(p.cdef.uv_strengths[i].primary,4);b.put(p.cdef.uv_strengths[i].secondary,2);
    }
   }
   if(c.restoration){
    bool any=false,uv=false;
    for(int i=0;i<3;i++){
     unsigned t=f.frame_restoration_type[i];if(t>3)return false;
     b.put(t?(t%3)+1:0,2);any|=t!=0;uv|=i && t;
    }
    if(any){
     auto l=f.log2_restoration_unit_size;
     if(!c.use_128x128_superblock)b.put(l[0]>6);
     if(c.use_128x128_superblock || l[0]>6)b.put(l[0]>7);
     if(uv)b.put(l[1]<l[0]);
    }
   }
  }
  if(!lossless)b.put(c.tx_mode==2);
  return true;
 }
 bool frame(Bytes &out,const DXVA_PicParams_AV1 &p,const Bytes &ctrl,const Bytes &data){
  const auto &c=p.coding;const auto &t=p.tiles;
  if(!t.cols || !t.rows || t.cols>64 || t.rows>64 || t.cols*t.rows>512 ||
     ctrl.size()!=sizeof(DXVA_Tile_AV1)*t.cols*t.rows || p.order_hint_bits>8 ||
     c.superres || p.seq_profile || p.format.mono_chrome || !p.format.subsampling_x ||
     !p.format.subsampling_y || p.format.frame_type==3 || p.film_grain.apply_grain)return false;
  bool key=p.format.frame_type==0,inter=p.format.frame_type==1;
  if(!key && (!serial || hints!=p.order_hint_bits))return false;
  if(key){hints=p.order_hint_bits;serial=0;anchorSpan=0;previousLeaf=255;disposableLeaves=false;golden=previousGolden=0;}
  unsigned refs[7]{},slot=0;
  if(inter){
   if(p.primary_ref_frame>7)return false;
   for(unsigned i=0;i<7;i++){
    unsigned index=p.frame_refs[i].Index;
    if(index>=8 || p.RefFrameMapTextureIndex[index]==255)return false;
    unsigned j=0;
    while(j<8 && slots[j].texture!=p.RefFrameMapTextureIndex[index])j++;
    if(j==8)return false;
    refs[i]=j;
   }
  }
  if(!key){
   if(inter && golden!=slots[refs[3]].age){
    previousGolden=golden;golden=slots[refs[3]].age;
   }
   // Observe whether the last displayed leaf was kept by the client.
   // Some encoders refresh a reference even at the bottom of the pyramid.
   if(previousLeaf!=255){
    auto end=std::end(p.RefFrameMapTextureIndex);
    disposableLeaves=std::find(std::begin(p.RefFrameMapTextureIndex),end,previousLeaf)==end;
    previousLeaf=255;
   }
   // DXVA omits refresh_frame_flags. In a hierarchical GOP prefer
   // replacing the previous picture in the same temporal layer, rather
   // than dropping the oldest long-term anchor.
   if(serial==1 && !p.format.show_frame && hints && std::has_single_bit(unsigned(p.order_hint)))
    anchorSpan=p.order_hint;
   int best=-10000;
   for(unsigned j=0;j<8;j++){
    unsigned texture=slots[j].texture;
    int rank=0;
    if(hints){
     unsigned sign=1u<<(hints-1),diff=p.order_hint-slots[j].hint;
     rank=int(diff&(sign-1))-int(diff&sign);
    }
    if(slots[j].age==golden)rank-=1024;
    if(slots[j].age==previousGolden && (!p.format.show_frame || (inter && refs[1]!=j)))rank-=512;
    if(disposableLeaves && anchorSpan>=4 && !p.format.show_frame && slots[j].hint &&
       std::min(anchorSpan,unsigned(p.order_hint)&(0u-p.order_hint))==
       std::min(anchorSpan,slots[j].hint&(0u-slots[j].hint)))rank+=1500;
    for(unsigned i=0;i<8;i++)if(i!=j && slots[i].texture==texture)rank=2048;
    if(std::find(std::begin(p.RefFrameMapTextureIndex),std::end(p.RefFrameMapTextureIndex),texture)==std::end(p.RefFrameMapTextureIndex))rank=4096;
    if(texture==p.CurrPicTextureIndex)rank=8192;
    if(rank>best || (rank==best && slots[j].age<slots[slot].age)){slot=j;best=rank;}
   }
  }
  out.insert(out.end(),{0x12,0});
  if(key)sequence(out,p);
  Writer b;
  b.put(0);b.put(p.format.frame_type,2);b.put(1);
  if(!key)b.put(0);
  b.put(c.disable_cdf_update);b.put(c.screen_content_tools);
  if(c.screen_content_tools)b.put(c.integer_mv);
  b.put(0);b.put(p.order_hint,hints);
  if(inter)b.put(p.primary_ref_frame,3);
  bool keep=true;
  if(inter && hints && p.format.show_frame)for(auto r:refs)if(slots[r].hint==p.order_hint)keep=false;
  // A displayed leaf between adjacent hidden references does not
  // displace a long-term reference in a dyadic prediction pyramid.
  if(inter && anchorSpan>=4 && p.format.show_frame && (p.order_hint&1)){
   bool before=false,after=false;
   for(auto r:refs){
    before|=slots[r].hint+1==p.order_hint;
    after|=slots[r].hint==unsigned(p.order_hint)+1;
   }
   if(before && after){
    previousLeaf=p.CurrPicTextureIndex;
    if(disposableLeaves)keep=false;
   }
  }
  if(!key)b.put(keep?1u<<slot:0,8);
  if(inter){
   if(hints)b.put(0);
   for(auto r:refs)b.put(r,3);
  }
  b.put(0);
  if(inter){
   if(!c.integer_mv)b.put(c.high_precision_mv);
   b.put(p.interp_filter==4);if(p.interp_filter!=4)b.put(p.interp_filter,2);
   b.put(c.switchable_motion_mode);
   if(hints && c.enable_ref_frame_mvs)b.put(c.use_ref_frame_mvs);
  }else if(c.screen_content_tools)b.put(c.intrabc);
  if(!c.disable_cdf_update)b.put(c.disable_frame_end_update_cdf);
  if(!tileInfo(b,p)||!filters(b,p))return false;
  if(inter){
   b.put(c.reference_mode);
   if(c.reference_mode && hints){
    int closest=-256,second=-256;bool future=false;
    for(auto r:refs){
     unsigned sign=1u<<(hints-1),diff=slots[r].hint-p.order_hint;
     int delta=int(diff&(sign-1))-int(diff&sign);
     if(delta>0)future=true;
     if(delta<0 && delta>closest){second=closest;closest=delta;}
     else if(delta<closest && delta>second)second=delta;
    }
    if(closest!=-256 && (future||second!=-256))b.put(c.skip_mode);
   }
   b.put(c.warped_motion);
  }
  b.put(c.reduced_tx_set);
  Slot current{};current.texture=p.CurrPicTextureIndex;current.hint=p.order_hint;current.age=++serial;
  for(unsigned i=0;i<7;i++){
   auto &r=p.frame_refs[i];unsigned type=inter?r.wmtype:0;
   current.gm[i][2]=current.gm[i][5]=65536;
   if(!inter)continue;
   b.put(type!=0);if(!type)continue;
   b.put(type==2);if(type!=2)b.put(type==1);
   auto param=[&](unsigned j){
    int ident=j==2 || j==5?65536:0;
    int prev=p.primary_ref_frame==7?ident:slots[refs[p.primary_ref_frame]].gm[i][j];
    int shift=j>=2?1:type==1?13+!c.high_precision_mv:10;
    int limit=type==1?1<<(9+c.high_precision_mv):4096;
    int value=(r.wmmat[j]>>shift)-(ident>>shift);
    int reference=(prev>>shift)-(ident>>shift);
    if(value < -limit || value>limit || reference < -limit || reference>limit)return false;
    b.signedSubexp(reference,value,limit);
    current.gm[i][j]=r.wmmat[j];return true;
   };
   if(type>=2 && (!param(2)||!param(3)))return false;
   if(type==3 && (!param(4)||!param(5)))return false;
   if(type==2){current.gm[i][4]=-current.gm[i][3];current.gm[i][5]=current.gm[i][2];}
   if(!param(0)||!param(1))return false;
  }
  if(c.film_grain)b.put(0);
  unsigned tiles=t.cols*t.rows;
  if(tiles>1)b.data.push_back(0);
  for(unsigned i=0;i<tiles;i++){
   DXVA_Tile_AV1 tile{};memcpy(&tile,ctrl.data()+i*sizeof(tile),sizeof(tile));
   if(tile.row!=i/t.cols || tile.column!=i%t.cols || !tile.DataSize ||
      tile.DataOffset>data.size() || tile.DataSize>data.size()-tile.DataOffset ||
      b.data.size()>33554432 || tile.DataSize>33554432-b.data.size())return false;
   if(i+1<tiles)for(unsigned j=0;j<4;j++)b.data.push_back(uint8_t((tile.DataSize-1)>>(8*j)));
   const auto *start=data.data()+tile.DataOffset;
   b.data.insert(b.data.end(),start,start+tile.DataSize);
  }
  b.obu(out,6);
  if(key)for(auto &s:slots)s=current;
  else {
   for(auto &s:slots)if(s.texture==current.texture)s.texture=255;
   if(keep)slots[slot]=current;
  }
  return true;
 }
};
}
