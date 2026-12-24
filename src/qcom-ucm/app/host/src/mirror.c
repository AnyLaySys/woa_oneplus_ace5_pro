#include <gtk/gtk.h>
#include <gst/app/gstappsrc.h>
#include "mirror.h"

typedef struct {
    View view;
    GtkWidget *window,*screen;
    GstElement *pipeline,*source;
    GstBus *bus;
    GdkEventSequence *contacts[10];
    gboolean full,closed;
} Mirror;

static unsigned key(unsigned k){
    k=gdk_keyval_to_upper(k);
    if((k>='A'&&k<='Z')||(k>='0'&&k<='9')||k==' ')return k;
    if(k>=GDK_KEY_F1&&k<=GDK_KEY_F12)return 112+k-GDK_KEY_F1;
    switch(k){
    case GDK_KEY_BackSpace:return 8;
    case GDK_KEY_Tab:case GDK_KEY_ISO_Left_Tab:return 9;
    case GDK_KEY_Return:case GDK_KEY_KP_Enter:return 13;
    case GDK_KEY_Shift_L:case GDK_KEY_Shift_R:return 16;
    case GDK_KEY_Control_L:case GDK_KEY_Control_R:return 17;
    case GDK_KEY_Alt_L:case GDK_KEY_Alt_R:return 18;
    case GDK_KEY_Escape:return 27;
    case GDK_KEY_Page_Up:return 33;
    case GDK_KEY_Page_Down:return 34;
    case GDK_KEY_End:return 35;
    case GDK_KEY_Home:return 36;
    case GDK_KEY_Left:return 37;
    case GDK_KEY_Up:return 38;
    case GDK_KEY_Right:return 39;
    case GDK_KEY_Down:return 40;
    case GDK_KEY_Insert:return 45;
    case GDK_KEY_Delete:return 46;
    case GDK_KEY_Super_L:return 91;
    default:break;
    }
    const char *symbols=";=,-./`",*rest="[\\]'";
    if(k>127)return 0;
    const char *p=strchr(symbols,k);
    if(p)return 186+(p-symbols);
    p=strchr(rest,k);
    return p?219+(p-rest):0;
}

static gboolean event(GtkWidget *widget,GdkEvent *e,Mirror *m){
    guint8 kind=2,id=0;
    guint16 flags=0;
    if(e->type==GDK_FOCUS_CHANGE&&!e->focus_change.in){
        command(&m->view,6,0,0,0,0);
        memset(m->contacts,0,sizeof(m->contacts));
    }
    if(e->type==GDK_DELETE){m->closed=TRUE;return TRUE;}
    if(e->type==GDK_KEY_PRESS||e->type==GDK_KEY_RELEASE){
        gboolean down=e->type==GDK_KEY_PRESS;
        if(e->key.keyval==GDK_KEY_F11){
            if(down){
                m->full=!m->full;
                if(m->full)gtk_window_fullscreen(GTK_WINDOW(m->window));
                else gtk_window_unfullscreen(GTK_WINDOW(m->window));
            }
        }else{
            guint k=e->key.keyval;
            gdk_keymap_translate_keyboard_state(gdk_keymap_get_for_display(gtk_widget_get_display(widget)),
                e->key.hardware_keycode,0,0,&k,NULL,NULL,NULL);
            unsigned vk=key(k);
            if(vk)command(&m->view,3,down,0,0,vk);
        }
        return TRUE;
    }
    if(widget!=m->screen)return FALSE;
    double x,y;
    if(!gdk_event_get_coords(e,&x,&y))return FALSE;
    switch(e->type){
    case GDK_BUTTON_PRESS:case GDK_BUTTON_RELEASE:
        if(e->button.button>3)return FALSE;
        flags=e->button.button==1?2:e->button.button==2?32:8;
        if(e->type==GDK_BUTTON_RELEASE)flags<<=1;
        break;
    case GDK_SCROLL:
        flags=0x800;
        if(e->scroll.direction==GDK_SCROLL_SMOOTH){
            if(!e->scroll.delta_y)return TRUE;
            id=e->scroll.delta_y<0?1:255;
        }else id=e->scroll.direction==GDK_SCROLL_UP?1:255;
        break;
    case GDK_TOUCH_BEGIN:case GDK_TOUCH_UPDATE:case GDK_TOUCH_END:case GDK_TOUCH_CANCEL:
        kind=4;
        flags=e->type==GDK_TOUCH_BEGIN?1:e->type==GDK_TOUCH_UPDATE?2:0;
        while(id<10&&m->contacts[id]!=(flags==1?NULL:e->touch.sequence))id++;
        if(id==10)return TRUE;
        m->contacts[id]=flags?e->touch.sequence:NULL;
        break;
    case GDK_MOTION_NOTIFY:break;
    default:return FALSE;
    }
    point(&m->view,gtk_widget_get_allocated_width(widget),gtk_widget_get_allocated_height(widget),x,y,kind,id,flags);
    return TRUE;
}

void MirrorClose(Mirror *m){
    if(!m)return;
    if(m->pipeline)gst_element_set_state(m->pipeline,GST_STATE_NULL);
    if(m->window){
        gtk_widget_destroy(m->window);
        gdk_display_flush(gdk_display_get_default());
    }
    gst_clear_object(&m->source);
    gst_clear_object(&m->bus);
    gst_clear_object(&m->pipeline);
    g_free(m);
}

int MirrorUpdate(Mirror **state,const guint8 *frame,size_t size,void *events,Send send,bool zh){
    Mirror *m=*state;
    if(!m){
        if(!gtk_init_check(NULL,NULL))return -1;
        gst_init(NULL,NULL);
        *state=m=g_new0(Mirror,1);
        m->view.events=events;
        m->view.send=send;
        g_autoptr(GError) error=NULL;
        m->pipeline=gst_parse_launch("appsrc name=src is-live=true format=time do-timestamp=true caps=video/x-h265,stream-format=byte-stream,alignment=au ! decodebin ! videoconvert ! gtksink name=sink sync=false async=false",&error);
        if(error)return -2;
        m->source=gst_bin_get_by_name(GST_BIN(m->pipeline),"src");
        m->bus=gst_element_get_bus(m->pipeline);
        g_autoptr(GstElement) sink=gst_bin_get_by_name(GST_BIN(m->pipeline),"sink");
        g_object_get(sink,"widget",&m->screen,NULL);
        if(!m->screen)return -3;
        m->window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(m->window),zh?"屏幕镜像":"Screen mirroring");
        gtk_container_add(GTK_CONTAINER(m->window),m->screen);
        g_object_unref(m->screen);
        gtk_widget_add_events(m->screen,GDK_POINTER_MOTION_MASK|GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_SCROLL_MASK|GDK_TOUCH_MASK);
        g_signal_connect(m->window,"event",G_CALLBACK(event),m);
        g_signal_connect(m->screen,"event",G_CALLBACK(event),m);
        if(gst_element_set_state(m->pipeline,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)return -4;
    }
    if(size){
        int w=GST_READ_UINT16_LE(frame),h=GST_READ_UINT16_LE(frame+2);
        if(!w||!h||w>8192||h>8192)return -5;
        if(w!=m->view.width||h!=m->view.height){
            m->view.width=w;
            m->view.height=h;
            gtk_window_resize(GTK_WINDOW(m->window),w,h);
            gtk_widget_show_all(m->window);
        }
        GstBuffer *buffer=gst_buffer_new_allocate(NULL,size-4,NULL);
        gst_buffer_fill(buffer,0,frame+4,size-4);
        if(gst_app_src_push_buffer(GST_APP_SRC(m->source),buffer)!=GST_FLOW_OK)return -6;
    }
    while(gtk_events_pending())gtk_main_iteration_do(FALSE);
    g_autoptr(GstMessage) error=gst_bus_pop_filtered(m->bus,GST_MESSAGE_ERROR);
    return error?-7:m->closed;
}
