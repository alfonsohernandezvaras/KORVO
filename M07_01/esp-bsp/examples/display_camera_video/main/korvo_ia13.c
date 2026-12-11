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
/* EXP04: una palabra atomica: estado en bits altos, porcentaje abajo. */
static atomic_uint progress;
unsigned ia13_progress(void){return atomic_load(&progress);}
static void publish(unsigned state,unsigned pct){atomic_store(&progress,(state<<8)|pct);}
static unsigned done_images, total_images;
static void advance(void){
    done_images++;
    unsigned pct=total_images? (unsigned)((100ULL*done_images)/total_images):0;
    publish(1,pct>99?99:pct);
}
bool ia13_busy(void){return atomic_load(&busy);}
static const char *TAG="IA13";
typedef struct { unsigned count; double sum[5]; int64_t read_us, calc_us; } stats_t;
static int inspect(const char *path, unsigned char *rgb, float *gray, stats_t *a) {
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
    double sum=0, sq=0;
    for(int i=0;i<N;i++){float v=.299f*rgb[3*i]+.587f*rgb[3*i+1]+.114f*rgb[3*i+2]; gray[i]=v; sum+=v; sq+=v*v; dark+=(v<=5); bright+=(v>=250);}
    double mean=sum/N, sd=sqrt(fmax(0,sq/N-mean*mean));
    for(int y=1;y<127;y++) for(int x=1;x<127;x++){int i=y*128+x; double l=4*gray[i]-gray[i-1]-gray[i+1]-gray[i-128]-gray[i+128]; lap+=l; lap2+=l*l;}
    double m=lap/(126*126);
    double values[5]={mean,sd,fmax(0,lap2/(126*126)-m*m),100.0*dark/N,100.0*bright/N};
    for (int j=0;j<5;j++) { a->sum[j]+=values[j]; }
    a->count++;
    a->read_us+=t1-t0;
    a->calc_us+=esp_timer_get_time()-t1;
    return 1;
}
static void report(const char *label, const stats_t *a) {
    if (!a->count) { ESP_LOGW(TAG,"EXP03 %s sin imagenes validas",label); return; }
    ESP_LOGI(TAG,"EXP03 %s n=%u luma=%.2f contraste=%.2f nitidez=%.2f negros=%.2f%% blancos=%.2f%% lectura_us=%lld calculo_us=%lld",label,a->count,a->sum[0]/a->count,a->sum[1]/a->count,a->sum[2]/a->count,a->sum[3]/a->count,a->sum[4]/a->count,(long long)a->read_us,(long long)a->calc_us);
}
static void scan(const char *dir, unsigned char *rgb, float *gray, stats_t *a) {
    for (int i=1;i<=5;i++) {
        char path[512];
        int n=snprintf(path,sizeof(path),"%s/rostro_%d.ppm",dir,i);
        if (n<0 || (size_t)n>=sizeof(path) || !inspect(path,rgb,gray,a)) { ESP_LOGW(TAG,"EXP03 PPM invalido indice=%d",i); }
        advance();
        vTaskDelay(1);
    }
}
static void worker(void *arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
        int64_t start=esp_timer_get_time();
        unsigned char *rgb=heap_caps_malloc(N*3,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        float *gray=heap_caps_malloc(N*sizeof(float),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (!rgb || !gray) { free(rgb); free(gray); publish(3,0); atomic_store(&busy,false); ESP_LOGE(TAG,"PSRAM insuficiente"); continue; }
        stats_t temp={0}, ref={0};

        DIR *d=opendir(ROOT "/identity/face/images");
        unsigned folders=0, planned=0;
        if (d) {
            struct dirent *entry;
            while ((entry=readdir(d))) {
                if(entry->d_name[0]<'0'||entry->d_name[0]>'9') continue;
                char path[384]; struct stat st;
                int n=snprintf(path,sizeof(path),ROOT "/identity/face/images/%s",entry->d_name);
                if(n>=0 && (size_t)n<sizeof(path) && !stat(path,&st) && S_ISDIR(st.st_mode)) planned++;
                vTaskDelay(1);
            }
            rewinddir(d);
        }
        done_images=0; total_images=5+planned*5;
        scan(ROOT "/temp",rgb,gray,&temp);
        if (d) {
            struct dirent *e;
            while ((e=readdir(d))) {
                if (e->d_name[0]<'0' || e->d_name[0]>'9') { continue; }
                char path[384];
                int n=snprintf(path,sizeof(path),ROOT "/identity/face/images/%s",e->d_name);
                struct stat st;
                if (n<0 || (size_t)n>=sizeof(path) || stat(path,&st) || !S_ISDIR(st.st_mode)) { continue; }
                folders++;
                scan(path,rgb,gray,&ref);
            }
            closedir(d);
        } else { ESP_LOGW(TAG,"EXP03 referencias no disponibles"); }
        report("TEMP",&temp); report("REF_GLOBAL",&ref);
        if (temp.count==5 && folders && ref.count==folders*5) {
            ESP_LOGI(TAG,"EXP03 delta tecnico TEMP-REF luma=%+.2f contraste=%+.2f nitidez=%+.2f negros_pp=%+.2f blancos_pp=%+.2f",temp.sum[0]/temp.count-ref.sum[0]/ref.count,temp.sum[1]/temp.count-ref.sum[1]/ref.count,temp.sum[2]/temp.count-ref.sum[2]/ref.count,temp.sum[3]/temp.count-ref.sum[3]/ref.count,temp.sum[4]/temp.count-ref.sum[4]/ref.count);
        } else { ESP_LOGW(TAG,"EXP03 conjuntos incompletos; sin delta"); }
        free(rgb); free(gray);
        ESP_LOGI(TAG,"EXP03 FINAL carpetas=%u validos=%u invalidos=%u ms=%lld internal=%u psram=%u",folders,temp.count+ref.count,5+folders*5-temp.count-ref.count,(long long)((esp_timer_get_time()-start)/1000),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        publish(temp.count==5 && folders && folders==planned && ref.count==folders*5 ? 2 : 3,100);
        atomic_store(&busy,false);
    }
}
void ia13_init(void){if(!task && xTaskCreatePinnedToCore(worker,"ia13_diag",6144,NULL,2,&task,1)!=pdPASS){task=NULL;ESP_LOGE(TAG,"No se pudo crear tarea");}}
void ia13_notify(void){if(task && !atomic_exchange(&busy,true)){publish(1,0); ESP_LOGI(TAG,"FIX01 INICIO diferido");xTaskNotifyGive(task);}}
