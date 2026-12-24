#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/pvr_drm.h>
#define P(x) ((__u64)(unsigned long)(x))
static double ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}
static const char *state(void){static char s[32];FILE*f=fopen("/sys/devices/platform/soc/13000000.gpu/power/runtime_status","r");s[0]=0;if(f){if(fgets(s,32,f))s[strcspn(s,"\n")]=0;fclose(f);}return s;}
int main(void){
 int fd=open("/dev/dri/renderD128",O_RDWR); if(fd<0){perror("open");return 1;}
 struct drm_pvr_dev_query_gpu_info g={0}; struct drm_pvr_ioctl_dev_query_args q={.type=DRM_PVR_DEV_QUERY_GPU_INFO_GET,.size=sizeof g,.pointer=P(&g)};
 if(ioctl(fd,DRM_IOCTL_PVR_DEV_QUERY,&q)){perror("query");return 1;}
 printf("GPU %d.%d.%d.%d, phantoms %u\n",(int)(g.gpu_id>>48),(int)(g.gpu_id>>32&65535),(int)(g.gpu_id>>16&65535),(int)(g.gpu_id&65535),g.num_phantoms);
 struct drm_pvr_heap h[DRM_PVR_HEAP_COUNT]={0}; struct drm_pvr_dev_query_heap_info hi={.heaps={.stride=sizeof h[0],.count=DRM_PVR_HEAP_COUNT,.array=P(h)}};
 q=(struct drm_pvr_ioctl_dev_query_args){.type=DRM_PVR_DEV_QUERY_HEAP_INFO_GET,.size=sizeof hi,.pointer=P(&hi)}; if(ioctl(fd,DRM_IOCTL_PVR_DEV_QUERY,&q)){perror("heaps");return 1;}
 __u64 base=h[DRM_PVR_HEAP_GENERAL].base; printf("memory area at %llx\n",(unsigned long long)base);
 int bad=0; double worst=0,sum=0; int n=0;
 for(int round=0;round<4;round++){
  usleep(400000); printf("asleep before: %s; ",state());
  struct drm_pvr_ioctl_create_vm_context_args v={0}; if(ioctl(fd,DRM_IOCTL_PVR_CREATE_VM_CONTEXT,&v)){perror("vm");return 1;}
  for(int i=0;i<50;i++){
   struct drm_pvr_ioctl_create_bo_args b={.size=1<<20,.flags=DRM_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS}; if(ioctl(fd,DRM_IOCTL_PVR_CREATE_BO,&b)){perror("bo");return 1;}
   double t=ms(); struct drm_pvr_ioctl_vm_map_args m={.vm_context_handle=v.handle,.device_addr=base+(1<<21),.handle=b.handle,.size=1<<20};
   if(ioctl(fd,DRM_IOCTL_PVR_VM_MAP,&m)){bad++;perror("map");}
   struct drm_pvr_ioctl_vm_unmap_args u={.vm_context_handle=v.handle,.device_addr=base+(1<<21),.size=1<<20}; if(ioctl(fd,DRM_IOCTL_PVR_VM_UNMAP,&u)){bad++;perror("unmap");}
   t=ms()-t; if(t>worst)worst=t; sum+=t; n++; struct drm_gem_close c={.handle=b.handle}; ioctl(fd,DRM_IOCTL_GEM_CLOSE,&c);
  }
  struct drm_pvr_ioctl_destroy_vm_context_args d={.handle=v.handle}; ioctl(fd,DRM_IOCTL_PVR_DESTROY_VM_CONTEXT,&d); printf("after work: %s\n",state());
 }
 printf("%d jobs, %d failed, %.2f ms on average, %.1f ms at most\n",n,bad,sum/n,worst); return bad!=0; }
