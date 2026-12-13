/* MFN05-D: authenticated read-only inspection of immutable staging versions. */
static esp_err_t m5d_list(httpd_req_t *r)
{
    char root[160], base[200], path[240], line[100];
    if (!fs_ready(r, root, sizeof(root))) return ESP_OK;
    snprintf(base,sizeof(base),"%s/identity/face/maquetas",korvo_storage_root());
    DIR *d=opendir(base);
    if(!d) return fs_reply(r,"404 Not Found","{\"ok\":false,\"error\":\"maquetas directory\"}");
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    esp_err_t e=httpd_resp_sendstr_chunk(r,"{\"ok\":true,\"versions\":[");
    bool first=true; struct dirent *x;
    while(e==ESP_OK && (x=readdir(d))) {
        if(!fs_rut(x->d_name)) continue;
        char rut[16]; snprintf(rut,sizeof(rut),"%.10s",x->d_name);
        snprintf(path,sizeof(path),"%s/%s",base,rut);
        DIR *v=opendir(path); if(!v) continue;
        struct dirent *y;
        while(e==ESP_OK && (y=readdir(v))) {
            if(!m5_hex(y->d_name,32)) continue;
            snprintf(line,sizeof(line),"%s{\"rut\":\"%s\",\"version\":\"%.32s\"}",first?"":",",rut,y->d_name);
            e=httpd_resp_sendstr_chunk(r,line); first=false;
        }
        closedir(v);
    }
    closedir(d);
    if(e==ESP_OK)e=httpd_resp_sendstr_chunk(r,"]}");
    if(e==ESP_OK)e=httpd_resp_sendstr_chunk(r,NULL);
    return e;
}
static bool m5d_read(const char *path, unsigned char *buf,size_t cap,size_t *n,char hash[65])
{
    FILE *f=fopen(path,"rb"); if(!f)return false;
    *n=fread(buf,1,cap,f);
    bool ok=*n>0 && *n<cap && feof(f) && !ferror(f);
    if(fclose(f))ok=false;
    if(!ok)return false;
    buf[*n]=0;
    return m5_hash(buf,*n,hash);
}
static esp_err_t m5d_verify(httpd_req_t *r)
{
    char root[160],rut[16],ver[33],base[240],path[320],hashes[9][65]={{0}};
    char expected[8][65]={{0}},stamp[65]={0};
    bool valid[9]={0},ok=false; size_t sizes[9]={0},n=0;
    unsigned char *buf=NULL; const char *err="manifest";
    if(!fs_ready(r,root,sizeof(root)))return ESP_OK;
    if(httpd_req_get_hdr_value_str(r,"X-Face-Rut",rut,sizeof(rut))!=ESP_OK || !fs_rut(rut) ||
       httpd_req_get_hdr_value_str(r,"X-Maqueta-Version",ver,sizeof(ver))!=ESP_OK || !m5_hex(ver,32))
        return fs_reply(r,"400 Bad Request","{\"ok\":false,\"error\":\"rut/version\"}");
    snprintf(base,sizeof(base),"%s/identity/face/maquetas/%s/%s",korvo_storage_root(),rut,ver);
    if(psa_crypto_init()!=PSA_SUCCESS)return fs_reply(r,"500 Internal Server Error","{\"ok\":false,\"error\":\"crypto\"}");
    buf=heap_caps_malloc(100001,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!buf)return fs_reply(r,"503 Service Unavailable","{\"ok\":false,\"error\":\"psram\"}");
    snprintf(path,sizeof(path),"%s/%s",base,m5_names[8]);
    if(!m5d_read(path,buf,801,&n,hashes[8]))goto done;
    sizes[8]=n;
    char *p=(char*)buf; unsigned seen=0;
    while(*p){
        char *end=strchr(p,'\n'); if(!end)goto done;
        *end=0;
        if(end>p && end[-1]=='\r')end[-1]=0;
        if(strlen(p)<67 || p[64]!=' ' || p[65]!=' ')goto done;
        int idx=-1; for(int i=0;i<8;i++)if(!strcmp(p+66,m5_names[i]))idx=i;
        if(idx<0 || (seen&(1u<<idx)))goto done;
        memcpy(expected[idx],p,64); expected[idx][64]=0;
        if(!m5_hex(expected[idx],64))goto done;
        seen|=1u<<idx; p=end+1;
    }
    if(seen!=255)goto done;
    valid[8]=true;
    err="file/hash/schema";
    for(int i=0;i<8;i++){
        snprintf(path,sizeof(path),"%s/%s",base,m5_names[i]);
        if(!m5d_read(path,buf,100001,&n,hashes[i]))continue;
        sizes[i]=n;
        if(strcmp(hashes[i],expected[i]))continue;
        if(i<5)valid[i]=n==49167 && !memcmp(buf,"P6\n128 128\n255\n",15);
        else if(memchr(buf,0,n))valid[i]=false;
        else if(i<7)valid[i]=m5_json(i,(char*)buf,rut,NULL);
        else {
            cJSON *j=cJSON_Parse((char*)buf);
            const char *s=j?m5_str(j,"captured_at"):NULL;
            if(s && *s && strlen(s)<sizeof(stamp)){
                memcpy(stamp,s,strlen(s)+1);
                valid[i]=m5_eq(j,"rut",rut)&&cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j,"authorization"));
            }
            cJSON_Delete(j);
        }
    }
    ok=true; for(int i=0;i<9;i++)if(!valid[i])ok=false;
    if(ok)err="";
done:
    free(buf);
    ESP_LOGI("MFN05D","SD verify version=%.32s result=%s (NO AUTORIZA)",ver,ok?"OK":"FAIL");
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    char line[256];
    snprintf(line,sizeof(line),"{\"ok\":%s,\"version\":\"%s\",\"authorization\":false,\"error\":\"%s\",\"files\":[",ok?"true":"false",ver,err);
    esp_err_t e=httpd_resp_sendstr_chunk(r,line);
    for(int i=0;i<9&&e==ESP_OK;i++){
        snprintf(line,sizeof(line),"%s{\"name\":\"%.30s\",\"size\":%u,\"sha256\":\"%.64s\",\"valid\":%s}",i?",":"",m5_names[i],(unsigned)sizes[i],hashes[i],valid[i]?"true":"false");
        e=httpd_resp_sendstr_chunk(r,line);
    }
    if(e==ESP_OK)e=httpd_resp_sendstr_chunk(r,"]}");
    if(e==ESP_OK)e=httpd_resp_sendstr_chunk(r,NULL);
    return e;
}
