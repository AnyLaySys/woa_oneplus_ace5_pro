#include <gio/gio.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>

#define DC "org.gnome.Mutter.DisplayConfig"
#define PATH_DC "/org/gnome/Mutter/DisplayConfig"
#define CAST "org.gnome.Mutter.ScreenCast"
#define CALL(name,path,iface,method,args) g_dbus_connection_call_sync(bus,name,path,iface,method,args,NULL,0,5000,NULL,NULL)

typedef struct {
    const char *id;
    int width,height;
} Mode;

static gboolean configure(GDBusConnection *bus,const char *connector)
{
    g_autoptr(GVariant) state=CALL(DC,PATH_DC,DC,"GetCurrentState",NULL);
    if(!state)return FALSE;
    guint serial;
    g_autoptr(GVariantIter) monitors=NULL,layout=NULL;
    g_variant_get(state,"(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})*)",&serial,&monitors,&layout,NULL);
    g_autoptr(GHashTable) current=g_hash_table_new_full(g_str_hash,g_str_equal,NULL,g_free);
    const char *port,*id,*target=NULL;
    double hz=0,rate;
    int w,h;
    GVariantIter *modes;
    while(g_variant_iter_next(monitors,"((&s&s&s&s)a(siiddada{sv})*)",&port,NULL,NULL,NULL,&modes,NULL)){
        GVariant *props;
        while(g_variant_iter_next(modes,"(&siidd*@a{sv})",&id,&w,&h,&rate,NULL,NULL,&props)){
            if(!strcmp(port,connector)&&w==1600&&h==900&&rate>hz){target=id;hz=rate;}
            gboolean active;
            if(g_variant_lookup(props,"is-current","b",&active)&&active){
                Mode *m=g_new(Mode,1);
                *m=(Mode){id,w,h};
                g_hash_table_insert(current,(void*)port,m);
            }
            g_variant_unref(props);
        }
        g_variant_iter_free(modes);
    }
    if(!target)return FALSE;
    Mode *mode=g_hash_table_lookup(current,connector);
    if(mode&&!strcmp(mode->id,target))return TRUE;
    g_auto(GVariantBuilder) screens=G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("a(iiduba(ssa{sv}))"));
    int x,y,right=0;
    guint rotation;
    gboolean primary;
    double scale;
    GVariantIter *outputs;
    while(g_variant_iter_next(layout,"(iiduba(ssss)*)",&x,&y,&scale,&rotation,&primary,&outputs,NULL)){
        g_auto(GVariantBuilder) group=G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("a(ssa{sv})"));
        int width=0;
        while(g_variant_iter_next(outputs,"(&s&s&s&s)",&port,NULL,NULL,NULL)){
            if(!strcmp(port,connector))continue;
            mode=g_hash_table_lookup(current,port);
            if(!mode){g_variant_iter_free(outputs);return FALSE;}
            width=rotation%2?mode->height:mode->width;
            g_variant_builder_add(&group,"(ssa{sv})",port,mode->id,NULL);
        }
        g_variant_iter_free(outputs);
        if(width){
            right=MAX(right,x+(int)(width/scale+0.5));
            g_variant_builder_add(&screens,"(iiduba(ssa{sv}))",x,y,scale,rotation,primary,&group);
        }
    }
    g_auto(GVariantBuilder) extra=G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("a(ssa{sv})"));
    g_variant_builder_add(&extra,"(ssa{sv})",connector,target,NULL);
    g_variant_builder_add(&screens,"(iiduba(ssa{sv}))",right,0,1.0,0,FALSE,&extra);
    g_autoptr(GVariant) applied=CALL(DC,PATH_DC,DC,"ApplyMonitorsConfig",
        g_variant_new("(uua(iiduba(ssa{sv}))a{sv})",serial,1,&screens,NULL));
    return applied!=NULL;
}

static void ready(GDBusConnection *,const char *,const char *,const char *,const char *,GVariant *args,gpointer data)
{
    g_variant_get(args,"(u)",(guint*)data);
}

int capture(const char *connector)
{
    GDBusConnection *bus=g_bus_get_sync(G_BUS_TYPE_SESSION,NULL,NULL);
    if(!bus)return 1;
    for(int i=0;!configure(bus,connector);i++){
        if(i==59)return 1;
        g_usleep(100000);
    }
    GVariant *session=CALL(CAST,"/org/gnome/Mutter/ScreenCast",CAST,"CreateSession",g_variant_new("(a{sv})",NULL));
    if(!session)return 1;
    const char *path,*stream;
    g_variant_get(session,"(&o)",&path);
    GVariantBuilder options;
    g_variant_builder_init(&options,G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options,"{sv}","cursor-mode",g_variant_new_uint32(1));
    GVariant *monitor=CALL(CAST,path,CAST ".Session","RecordMonitor",g_variant_new("(sa{sv})",connector,&options));
    if(!monitor)return 1;
    g_variant_get(monitor,"(&o)",&stream);
    guint node=0;
    g_dbus_connection_signal_subscribe(bus,CAST,CAST ".Stream","PipeWireStreamAdded",stream,NULL,0,ready,&node,NULL);
    if(!CALL(CAST,path,CAST ".Session","Start",NULL))return 1;
    for(int i=0;!node;i++){
        if(i==500)return 1;
        g_main_context_iteration(NULL,FALSE);
        g_usleep(10000);
    }
    gst_init(NULL,NULL);
    char *spec=g_strdup_printf("pipewiresrc path=%u keepalive-time=500 ! videoconvert ! video/x-raw,format=I420 ! jpegenc quality=84 ! appsink name=out sync=false max-buffers=1 drop=true",node);
    GstElement *pipeline=gst_parse_launch(spec,NULL);
    if(!pipeline)return 1;
    GstAppSink *sink=GST_APP_SINK(gst_bin_get_by_name(GST_BIN(pipeline),"out"));
    if(!sink||gst_element_set_state(pipeline,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)return 1;
    GstSample *sample;
    while((sample=gst_app_sink_try_pull_sample(sink,5*GST_SECOND))){
        GstBuffer *buffer=gst_sample_get_buffer(sample);
        GstMapInfo map;
        if(!gst_buffer_map(buffer,&map,GST_MAP_READ))return 1;
        guint32 size=map.size;
        if(!fwrite(&size,4,1,stdout)||!fwrite(map.data,size,1,stdout)||fflush(stdout))return 1;
        gst_buffer_unmap(buffer,&map);
        gst_sample_unref(sample);
    }
    return 1;
}
