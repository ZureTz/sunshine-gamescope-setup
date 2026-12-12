/* Opt-in workaround for Sunshine's PipeWire memory-frame/DMABUF mismatch.
 * Only enabled in the Sunshine process. Forces format discovery to select
 * RAM upload; EGL context creation and texture upload remain unchanged. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
static int enabled;
__attribute__((constructor)) static void init(void) {
 char exe[4096]; ssize_t n=readlink("/proc/self/exe",exe,sizeof(exe)-1);
 const char *v=getenv("SUNSHINE_PIPEWIRE_FORCE_SHM");
 if(n<0||!v||strcmp(v,"1"))return;
 exe[n]=0;const char *b=strrchr(exe,'/');
 enabled=!strcmp(b?b+1:exe,"sunshine");
 if(enabled)fprintf(stderr,"[sunshine-shm] Explicit memory-frame conversion enabled\n");
}
static EGLBoolean formats(EGLDisplay d,EGLint max,EGLint *out,EGLint *count) {
 (void)d;(void)max;(void)out;
 static int reported;
 if(!reported++){fprintf(stderr,"[sunshine-shm] DMA-BUF format query intercepted; choosing RAM conversion\n");}
 if(count)*count=0;
 return EGL_TRUE;
}
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
 static __eglMustCastToProperFunctionPointerType (*real_get)(const char *);
 if(!real_get){
  void *(*real_symbol)(void *,const char *)=dlvsym(RTLD_NEXT,"dlsym","GLIBC_2.2.5");
  real_get=real_symbol(RTLD_NEXT,"eglGetProcAddress");
 }
 if(enabled&&!strcmp(name,"eglQueryDmaBufFormatsEXT"))
  return (__eglMustCastToProperFunctionPointerType)formats;
 return real_get?real_get(name):NULL;
}

/* Sunshine's GL loader resolves EGL through an explicit dlopen handle. */
void *dlsym(void *handle,const char *name){
 static void *(*real_symbol)(void *,const char *);
 if(!real_symbol)real_symbol=dlvsym(RTLD_NEXT,"dlsym","GLIBC_2.2.5");
 if(enabled&&!strcmp(name,"eglGetProcAddress"))return (void *)eglGetProcAddress;
 if(enabled&&!strcmp(name,"eglQueryDmaBufFormatsEXT"))return (void *)formats;
 return real_symbol(handle,name);
}
