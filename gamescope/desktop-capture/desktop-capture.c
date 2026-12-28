/* KWin desktop source for the existing Sunshine capture adapter.
 * Uses the same direct screencast protocol as Sunshine's KWin backend.
 * Emits one JSON descriptor, then blocks on Wayland events. No frame polling.
 */
#include <wayland-client.h>
#include "screencast-client.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <poll.h>
#include <stdint.h>
#include <unistd.h>

struct output { struct wl_output *obj; char name[256]; int width,height,x,y; };
static struct output outputs[32], *chosen;
static int count;
static struct zkde_screencast_unstable_v1 *manager;
static uint32_t manager_version;
static int virtual_mode;
static char virtual_name[256];
static int virtual_phys_w, virtual_phys_h;
static volatile sig_atomic_t stopping;
static int failed;
static void stop(int sig) { (void)sig; stopping=1; }
static void geometry(void *data, struct wl_output *o, int32_t x,int32_t y,int32_t pw,int32_t ph,int32_t sub,const char *make,const char *model,int32_t transform) {
    (void)o;(void)pw;(void)ph;(void)sub;(void)make;(void)model;(void)transform;
    struct output *p=data;p->x=x;p->y=y;
}
static void mode(void *data,struct wl_output *o,uint32_t flags,int32_t w,int32_t h,int32_t rate) {
    (void)o;(void)rate;if(flags&WL_OUTPUT_MODE_CURRENT){struct output *p=data;p->width=w;p->height=h;}
}
static void done(void *data,struct wl_output *o){(void)data;(void)o;}
static void scale(void *data,struct wl_output *o,int32_t s){(void)data;(void)o;(void)s;}
static void name(void *data,struct wl_output *o,const char *n){(void)o;snprintf(((struct output*)data)->name,256,"%s",n);}
static void description(void *data,struct wl_output *o,const char *s){(void)data;(void)o;(void)s;}
static const struct wl_output_listener output_listener={geometry,mode,done,scale,name,description};
static void global(void *data,struct wl_registry *r,uint32_t id,const char *interface,uint32_t version) {
    (void)data;
    if(!strcmp(interface,"zkde_screencast_unstable_v1")) {
        manager_version = version < 5 ? version : 5;
        manager=wl_registry_bind(r,id,&zkde_screencast_unstable_v1_interface,manager_version);
    }
    if(!strcmp(interface,"wl_output")&&count<32){
        struct output *p=&outputs[count++];
        p->obj=wl_registry_bind(r,id,&wl_output_interface,version<4?version:4);
        wl_output_add_listener(p->obj,&output_listener,p);
    }
}
static void remove_global(void *data,struct wl_registry *r,uint32_t id){(void)data;(void)r;(void)id;}
static const struct wl_registry_listener registry_listener={global,remove_global};
static void closed(void *data,struct zkde_screencast_stream_unstable_v1 *s){(void)data;(void)s;stopping=1;}
static void created(void *data,struct zkde_screencast_stream_unstable_v1 *s,uint32_t node){
    (void)data;(void)s;
    /* Output names are diagnostic only; node identity is checked by the adapter. */
    if (virtual_mode) {
        printf("{\"node\":%u,\"width\":%d,\"height\":%d,\"x\":0,\"y\":0,\"virtual\":true,\"output\":\"%s\"}\n",
               node, virtual_phys_w, virtual_phys_h, virtual_name);
    } else {
        printf("{\"node\":%u,\"width\":%d,\"height\":%d,\"x\":%d,\"y\":%d}\n",
               node, chosen->width, chosen->height, chosen->x, chosen->y);
    }
    fflush(stdout);
}
static void failure(void *data,struct zkde_screencast_stream_unstable_v1 *s,const char *error){
    (void)data;(void)s;fprintf(stderr,"KWin capture: %s\n",error);failed=1;stopping=1;
}
static const struct zkde_screencast_stream_unstable_v1_listener stream_listener={.closed=closed,.created=created,.failed=failure};
int main(int argc,char **argv){
    struct sigaction sa={.sa_handler=stop};sigaction(SIGTERM,&sa,NULL);sigaction(SIGINT,&sa,NULL);
    struct wl_display *d=wl_display_connect(NULL);if(!d){perror("KWin Wayland connection");return 1;}
    struct wl_registry *r=wl_display_get_registry(d);wl_registry_add_listener(r,&registry_listener,NULL);
    if(wl_display_roundtrip(d)<0||wl_display_roundtrip(d)<0)return 1;
    if(!manager){fprintf(stderr,"KWin screencast unavailable; check helper desktop permission file.\n");return 2;}
    struct zkde_screencast_stream_unstable_v1 *s = NULL;
    if (argc >= 6 && !strcmp(argv[1], "--virtual")) {
        int vw = atoi(argv[3]);
        int vh = atoi(argv[4]);
        double vscale = atof(argv[5]);
        if (vw <= 0 || vh <= 0 || vscale <= 0.1 || vscale > 4.0) {
            fprintf(stderr, "Invalid virtual output geometry: %s %s %s\n", argv[3], argv[4], argv[5]);
            return 3;
        }
        if (manager_version < 2) {
            fprintf(stderr, "KWin screencast protocol v%u does not support virtual outputs.\n", manager_version);
            return 2;
        }
        virtual_mode = 1;
        snprintf(virtual_name, sizeof(virtual_name), "%s", argv[2]);
        virtual_phys_w = (int)(vw * vscale + 0.5);
        virtual_phys_h = (int)(vh * vscale + 0.5);
        fprintf(stderr, "Creating virtual KDE output %s (%dx%d logical @ %.2fx => %dx%d)\n",
                virtual_name, vw, vh, vscale, virtual_phys_w, virtual_phys_h);
        if (manager_version >= 4) {
            s = zkde_screencast_unstable_v1_stream_virtual_output_with_description(
                manager, virtual_name, "Sunshine Virtual Display",
                vw, vh, wl_fixed_from_double(vscale),
                ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
        } else {
            s = zkde_screencast_unstable_v1_stream_virtual_output(
                manager, virtual_name,
                vw, vh, wl_fixed_from_double(vscale),
                ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
        }
    } else {
        for(int i=0;i<count;++i)if(outputs[i].width>0&&outputs[i].height>0&&
            (argc<2||!strcmp(outputs[i].name,argv[1]))){chosen=&outputs[i];break;}
        if(!chosen){fprintf(stderr,"Requested KDE output not found.\n");return 3;}
        fprintf(stderr,"Capturing KDE output %s at %dx%d\n",chosen->name,chosen->width,chosen->height);
        s=zkde_screencast_unstable_v1_stream_output(manager,chosen->obj,ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
    }
    zkde_screencast_stream_unstable_v1_add_listener(s,&stream_listener,NULL);
    while(!stopping){
        if(wl_display_prepare_read(d)!=0){if(wl_display_dispatch_pending(d)<0)break;continue;}
        wl_display_flush(d);
        struct pollfd p={.fd=wl_display_get_fd(d),.events=POLLIN};
        int n=poll(&p,1,-1);
        if(n>0&&(p.revents&POLLIN)){if(wl_display_read_events(d)<0)break;if(wl_display_dispatch_pending(d)<0)break;}
        else{wl_display_cancel_read(d);if(n>0)break;}
    }
    zkde_screencast_stream_unstable_v1_close(s);wl_display_flush(d);wl_display_disconnect(d);
    return failed?4:0;
}
