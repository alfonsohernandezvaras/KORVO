#include "korvo_ia13.h"
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#define ROOT "/sdcard/korvo"
#define N 16384
static TaskHandle_t task;
static atomic_bool busy;
bool ia13_busy(void){return atomic_load(&busy);}
static const char *TAG="IA13";
static int inspect(const char *path, unsigned char *rgb, float *gray) {
    int64_t t0=esp_timer_get_time();
    FILE *f=fopen(path,"rb"); if(!f) return 0;
    char header[15];
    int ok=fread(header,1,15,f)==15 && !memcmp(header,"P6\n128 128\n255\n",15) && fread(rgb,1,N*3,f)==N*3 && fgetc(f)==EOF && !ferror(f);
    if (fclose(f) != 0) {
        ok = 0;
    }
    if (!ok) {
        return 0;
    }
    int64_t t1=esp_timer_get_time();
    unsigned dark=0, bright=0; double lap=0, lap2=0;
    double sum=0, sq=0, edge=0;
    for(int i=0;i<N;i++){float v=.299f*rgb[3*i]+.587f*rgb[3*i+1]+.114f*rgb[3*i+2]; gray[i]=v; sum+=v; sq+=v*v; dark+=(v<=5); bright+=(v>=250);}
    double mean=sum/N, sd=sqrt(fmax(0,sq/N-mean*mean));
    for(int y=1;y<127;y++) for(int x=1;x<127;x++){int i=y*128+x; double l=4*gray[i]-gray[i-1]-gray[i+1]-gray[i-128]-gray[i+128]; lap+=l; lap2+=l*l;}
    for(int i=0;i<N;i++) gray[i]=sd>0.001?(gray[i]-mean)/sd:0;
    for(int y=1;y<127;y++) for(int x=1;x<127;x++){int i=y*128+x; edge+=hypotf(gray[i+1]-gray[i-1],gray[i+128]-gray[i-128]);}
    ESP_LOGI(TAG,"PPM OK luminancia=%.2f desviacion=%.2f borde=%.3f",mean,sd,edge/(126*126));
    double m=lap/(126*126);
    ESP_LOGI(TAG,"EXP02 calidad nitidez=%.2f negros=%.2f%% blancos=%.2f%% lectura_us=%lld calculo_us=%lld",fmax(0,lap2/(126*126)-m*m),100.0*dark/N,100.0*bright/N,(long long)(t1-t0),(long long)(esp_timer_get_time()-t1));
    return 1;
}
static void worker(void *arg){
    (void)arg;
    for(;;){ulTaskNotifyTake(pdTRUE,portMAX_DELAY); int64_t start=esp_timer_get_time();
        unsigned char *rgb=heap_caps_malloc(N*3,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        float *gray=heap_caps_malloc(N*sizeof(float),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!rgb||!gray){ESP_LOGE(TAG,"PSRAM insuficiente"); free(rgb);free(gray);atomic_store(&busy,false);continue;}
        ESP_LOGI(TAG,"EXP02 MEM buffers internal=%u psram=%u",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        unsigned folders=0,valid=0,invalid=0, temp_ok=0, ref_ok=0; int64_t ref_us=0;
        const char *roots[]={ROOT "/temp",ROOT "/identity/face/images"};
        for(int r=0;r<2;r++){
            DIR *d=opendir(roots[r]); if(!d){ESP_LOGW(TAG,"Directorio no disponible %d",r);continue;}
            struct dirent *e; while((e=readdir(d))){if(e->d_name[0]=='.')continue;
                char p[512]; int n=snprintf(p,sizeof(p),"%s/%s",roots[r],e->d_name); if(n<0||n>=sizeof(p))continue;
                struct stat st; if(stat(p,&st))continue;
                if(r==0 && S_ISREG(st.st_mode) && strstr(e->d_name,".ppm")){if(inspect(p,rgb,gray)){valid++;temp_ok++;}else invalid++;}
                if(r==1 && S_ISDIR(st.st_mode)){folders++; DIR *sub=opendir(p); if(!sub)continue; struct dirent *s; while((s=readdir(sub))){if(s->d_name[0]=='.'||!strstr(s->d_name,".ppm"))continue; char q[768]; int k=snprintf(q,sizeof(q),"%s/%s",p,s->d_name); if(k<0||k>=sizeof(q))continue; /* Storage validation only: no reference image feature extraction. */ int64_t rt=esp_timer_get_time(); FILE *f=fopen(q,"rb"); char h[15]; int ok=0; if(f){ok=fread(h,1,15,f)==15&&!memcmp(h,"P6\n128 128\n255\n",15)&&fread(rgb,1,N*3,f)==N*3&&fgetc(f)==EOF&&!ferror(f);if(fclose(f)!=0)ok=0;} ref_us+=esp_timer_get_time()-rt; if(ok){valid++;ref_ok++;}else invalid++; vTaskDelay(1);} closedir(sub);}
                vTaskDelay(1);
            } closedir(d);
        }
        free(rgb);free(gray); ESP_LOGI(TAG,"EXP02 resumen temp_ok=%u ref_ok=%u ref_lectura_us=%lld internal=%u psram=%u",temp_ok,ref_ok,(long long)ref_us,(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)); ESP_LOGI(TAG,"FINAL carpetas=%u validos=%u invalidos=%u ms=%lld",folders,valid,invalid,(long long)((esp_timer_get_time()-start)/1000));
        atomic_store(&busy,false);
    }
}
void ia13_init(void){if(!task && xTaskCreatePinnedToCore(worker,"ia13_diag",6144,NULL,2,&task,1)!=pdPASS){task=NULL;ESP_LOGE(TAG,"No se pudo crear tarea");}}
void ia13_notify(void){if(task && !atomic_exchange(&busy,true)){ESP_LOGI(TAG,"FIX01 INICIO diferido");xTaskNotifyGive(task);}}
