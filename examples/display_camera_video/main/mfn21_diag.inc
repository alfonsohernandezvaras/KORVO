#include "mfn21_a.h"
static esp_err_t mfn21_diag(httpd_req_t *r)
{
    int64_t start = esp_timer_get_time();
    int result = mfn21_a_run();
    char body[160];
    snprintf(body, sizeof(body), "{\"synthetic_only\":true,\"pass\":%s,\"cases\":5,\"elapsed_us\":%lld}", result == 0 ? "true" : "false", (long long)(esp_timer_get_time()-start));
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, body);
}
