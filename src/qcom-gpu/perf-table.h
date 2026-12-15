#pragma once
typedef struct { ULONG Khz,Level,Bandwidth,Acd,Mask; } GPU_OPP;
static const GPU_OPP GpuOpps[]={
 {222000,52,2136718,0,31},{342000,56,5285156,0,31},
 {389000,60,6074218,0xc8285ffd,31},{443000,64,6074218,0xc02e5ffd,31},{525000,80,6074218,0xc02e5ffd,31},
 {607000,128,8171875,0xa82e5ffd,31},{660000,144,8171875,0x882c5ffd,31},{734000,192,12449218,0xa82a5ffd,31},
 {832000,224,16500000,0x882a5ffd,31},{900000,256,16500000,0x882a5ffd,31},
 {967000,320,19376000,0x882a5ffd,31},{1050000,416,19376000,0xa8295ffd,31},
 {1100000,448,19376000,0x88295ffd,31},{1150000,448,19376000,0x88295ffd,31},{1200000,452,19376000,0x88295ffd,31}};
static ULONG GpuSpeedMask(ULONG fuse) {
    switch(fuse){case 0:case 252:return 1;case 242:return 2;case 232:return 4;case 221:return 8;case 190:return 16;default:return 1;}
}
