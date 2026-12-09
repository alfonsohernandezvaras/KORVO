/* EXP05 LAB: authenticated, read-only photographic inspection. */
static esp_err_t lab_page(httpd_req_t *r) {
    if (!auth(r)) return fs_reply(r,"403 Forbidden","{\"ok\":false}");
    httpd_resp_set_type(r,"text/html; charset=utf-8");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_sendstr(r,
    "<!doctype html><meta charset=utf-8><title>IA13 LAB</title><style>body{background:#101c26;color:#eee;font:16px Arial;padding:20px}section{display:flex;gap:12px;flex-wrap:wrap}canvas{width:160px;height:160px;image-rendering:auto}small{display:block}button,select{padding:8px;margin:8px}</style>"
    "<a href='/' style='color:white'>VOLVER</a><h1>IA13 LAB</h1><button id='reload'>ACTUALIZAR</button><p id='status'></p><h2>TEMP</h2><section id='temp'></section><h2>MAQUETA</h2><select id='ref'></select><section id='refs'></section>"
    "<script>const $=x=>document.getElementById(x);async function get(url){let r=await fetch(url,{cache:'no-store'});if(!r.ok)throw Error('HTTP '+r.status);return r;}"
    "async function show(id,set){let host=$(id);host.replaceChildren();let b=new Uint8Array(await (await get('/api/ia13/lab?set='+encodeURIComponent(set))).arrayBuffer());if(b.length!==245835)throw Error('Conjunto incompleto');for(let i=0;i<5;i++){let p=i*49167;if(new TextDecoder().decode(b.slice(p,p+15))!=='P6\\n128 128\\n255\\n')throw Error('PPM invalido');let c=document.createElement('canvas');c.width=c.height=128;let ctx=c.getContext('2d'),im=ctx.createImageData(128,128),sum=0,sq=0,clip=0;for(let j=0;j<16384;j++){let k=p+15+j*3;let y=.299*b[k]+.587*b[k+1]+.114*b[k+2];sum+=y;sq+=y*y;clip+=y<=5||y>=250;im.data.set([b[k],b[k+1],b[k+2],255],j*4);}ctx.putImageData(im,0,0);let d=document.createElement('div'),s=document.createElement('small');s.textContent=(i+1)+' | Luz '+(sum/16384).toFixed(1)+' | Contraste '+Math.sqrt(Math.max(0,sq/16384-(sum/16384)**2)).toFixed(1)+' | Saturacion '+(100*clip/16384).toFixed(1)+'%';d.append(c,s);host.append(d);}}"
    "async function ref(){try{await show('refs',$('ref').value);}catch(e){$('status').textContent=e.message;}}async function load(){ $('status').textContent='';try{await show('temp','temp');}catch(e){$('status').textContent='TEMP: '+e.message;}try{let d=await (await get('/api/faces/list')).json();$('ref').replaceChildren(...d.faces.filter(x=>x.complete).map(x=>new Option(x.rut,x.rut)));if($('ref').value)await ref();}catch(e){$('status').textContent=e.message;}}$('reload').onclick=load;$('ref').onchange=ref;load();</script>");
}
static esp_err_t lab_data(httpd_req_t *r) {
    char root[160],query[64],set[16],dir[192],path[256];
    if (!fs_ready(r,root,sizeof(root))) return ESP_OK;
    if (httpd_req_get_url_query_str(r,query,sizeof(query))!=ESP_OK || httpd_query_key_value(query,"set",set,sizeof(set))!=ESP_OK) return fs_reply(r,"400 Bad Request","{}");
    if (!strcmp(set,"temp")) snprintf(dir,sizeof(dir),"%s/temp",korvo_storage_root());
    else if (fs_rut(set)) snprintf(dir,sizeof(dir),"%s/%s",root,set);
    else return fs_reply(r,"400 Bad Request","{}");
    const size_t n=49167;
    unsigned char *buf=heap_caps_malloc(n*5,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if (!buf) return fs_reply(r,"503 Service Unavailable","{}");
    bool ok=true;
    for(int i=0;i<5 && ok;i++) {
        snprintf(path,sizeof(path),"%s/rostro_%d.ppm",dir,i+1);
        FILE *f=fopen(path,"rb"); if(!f){ok=false;break;}
        ok=fread(buf+i*n,1,n,f)==n && fgetc(f)==EOF && !ferror(f) && !memcmp(buf+i*n,"P6\n128 128\n255\n",15);
        fclose(f);
    }
    esp_err_t e;
    if(ok){httpd_resp_set_type(r,"application/octet-stream");httpd_resp_set_hdr(r,"Cache-Control","no-store");e=httpd_resp_send(r,(const char*)buf,n*5);}else e=fs_reply(r,"409 Conflict","{}");
    free(buf);return e;
}
