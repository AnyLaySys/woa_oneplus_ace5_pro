#include <stdint.h>
#include <stdbool.h>

typedef void (*Send)(void *,uint64_t);
typedef struct {
    int width,height;
    void *events;
    Send send;
} View;

static void command(View *v,uint8_t kind,uint8_t id,int x,int y,uint16_t flags){
    v->send(v->events,kind|((uint64_t)id<<8)|((uint64_t)x<<16)|((uint64_t)y<<32)|((uint64_t)flags<<48));
}

static void point(View *v,int w,int h,int x,int y,uint8_t kind,uint8_t id,uint16_t flags){
    if(w<=0||h<=0)return;
    if(w*v->height>h*v->width){
        int width=h*v->width/v->height;
        x-=(w-width)/2;
        w=width;
    }else{
        int height=w*v->height/v->width;
        y-=(h-height)/2;
        h=height;
    }
    if(w<2||h<2)return;
    if((x<0||y<0||x>=w||y>=h)&&!(kind==2?(flags&0x54):flags==0))return;
    command(v,kind,id,x<0?0:x>=w?65535:x*65535/(w-1),y<0?0:y>=h?65535:y*65535/(h-1),flags);
}
