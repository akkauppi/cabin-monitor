#include "ota.h"
#include "json_guard.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_log.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *TAG="cabin_ota";
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static char request_id[33], target[65], state[16]="idle", detail[49];
static _Atomic bool pending, baseline_pending;
static bool validation_failed;
static uint64_t started;
static uint64_t millis(void) { return (uint64_t)esp_timer_get_time()/1000; }
static void running_sha256(char out[65]) {
    /* esp_app_get_elf_sha256() is truncated to CONFIG_APP_RETRIEVE_LEN_ELF_SHA
     * (nine characters by default). OTA identities require all 32 bytes. */
    const volatile uint8_t *bytes=esp_app_get_description()->app_elf_sha256;
    for (unsigned i=0;i<32;i++) snprintf(out+i*2,3,"%02x",bytes[i]);
}
static bool hex(const char *text,size_t n) {
    if (!text || strlen(text)!=n) return false;
    for (size_t i=0;i<n;i++) if (!((text[i]>='0'&&text[i]<='9')||(text[i]>='a'&&text[i]<='f'))) return false;
    return true;
}
static const char *string(const cJSON *j,const char *key) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(j,key);
    return cJSON_IsString(v)?v->valuestring:NULL;
}
static bool persist(const char *id,const char *elf,const char *status,const char *why) {
    nvs_handle_t n;
    esp_err_t e=nvs_open("cabin_ota",NVS_READWRITE,&n);
    if (e!=ESP_OK) return false;
    /* A single blob makes the attempt marker atomic across power loss. */
    struct { char id[33],elf[65],status[16],why[49]; } saved={0};
    snprintf(saved.id,sizeof saved.id,"%s",id);
    snprintf(saved.elf,sizeof saved.elf,"%s",elf);
    snprintf(saved.status,sizeof saved.status,"%s",status);
    snprintf(saved.why,sizeof saved.why,"%s",why);
    e=nvs_set_blob(n,"attempt",&saved,sizeof saved);
    if (e==ESP_OK) e=nvs_commit(n);
    nvs_close(n);
    if (e!=ESP_OK) return false;
    portENTER_CRITICAL(&lock);
    memcpy(request_id,saved.id,sizeof request_id); memcpy(target,saved.elf,sizeof target);
    memcpy(state,saved.status,sizeof state); memcpy(detail,saved.why,sizeof detail);
    portEXIT_CRITICAL(&lock);
    return true;
}
void cabin_ota_init(void) {
    started=millis();
    esp_ota_img_states_t status;
    esp_err_t found=esp_ota_get_state_partition(esp_ota_get_running_partition(),&status);
    pending=found==ESP_OK && status==ESP_OTA_IMG_PENDING_VERIFY;
    baseline_pending=found!=ESP_OK || status==ESP_OTA_IMG_UNDEFINED;
    nvs_handle_t n;
    struct { char id[33],elf[65],status[16],why[49]; } saved={0};
    size_t size=sizeof saved;
    if (nvs_open("cabin_ota",NVS_READONLY,&n)==ESP_OK) {
        esp_err_t e=nvs_get_blob(n,"attempt",&saved,&size); nvs_close(n);
        if (e==ESP_OK && size==sizeof saved && saved.id[32]==0 && saved.elf[64]==0 && saved.status[15]==0 && saved.why[48]==0 &&
            hex(saved.id,32) && hex(saved.elf,64)) {
            memcpy(request_id,saved.id,sizeof request_id); memcpy(target,saved.elf,sizeof target);
            memcpy(state,saved.status,sizeof state); memcpy(detail,saved.why,sizeof detail);
            char running[65]; running_sha256(running);
            if (!strcmp(state,"downloading")) persist(request_id,target,"failed","interrupted");
            else if (!strcmp(state,"booting") && strcmp(running,target)) persist(request_id,target,"failed","rolled_back");
            else if (!strcmp(state,"booting") && !pending) persist(request_id,target,"confirmed","");
        }
    }
    ESP_LOGI(TAG,"Slot %s; validation %s",esp_ota_get_running_partition()->label,pending?"pending":"complete");
}
void cabin_ota_report(cJSON *j) {
    char id[33],status[16],why[49],elf[65];
    portENTER_CRITICAL(&lock);
    memcpy(id,request_id,sizeof id); memcpy(status,state,sizeof status); memcpy(why,detail,sizeof why);
    portEXIT_CRITICAL(&lock);
    running_sha256(elf);
    cJSON_AddStringToObject(j,"elf_sha256",elf);
    cJSON_AddStringToObject(j,"ota_request_id",id);
    cJSON_AddStringToObject(j,"ota_status",status);
    cJSON_AddStringToObject(j,"ota_detail",why);
}
void cabin_ota_validate(bool healthy,bool cloud_acknowledged) {
    if ((!pending && !baseline_pending) || validation_failed) return;
    uint64_t elapsed=millis()-started;
    if (elapsed>=90000 && healthy && cloud_acknowledged) {
        /* A first USB installation has no OTA metadata. Establish a tested
         * fallback only after the same working-monitor checks used after OTA. */
        if (baseline_pending && esp_ota_set_boot_partition(esp_ota_get_running_partition())!=ESP_OK) return;
        if (esp_ota_mark_app_valid_cancel_rollback()==ESP_OK) {
            if (request_id[0]) persist(request_id,target,"confirmed","");
            pending=false; baseline_pending=false;
            ESP_LOGI(TAG,"New firmware validated: monitoring, storage and cloud acknowledgement");
        }
    } else if (elapsed>=300000 && pending) {
        ESP_LOGE(TAG,"New firmware did not pass startup checks; returning to previous slot");
        if (request_id[0]) persist(request_id,target,"failed","startup_check_failed");
        esp_ota_mark_app_invalid_rollback_and_reboot();
        validation_failed=true;
        /* Without a valid fallback, preserve monitoring rather than erase data
         * or repeatedly reboot. Cloud health retains the failed result. */
    }
}
bool cabin_ota_install(const cabin_config_t *c,const cJSON *j) {
    if (!cJSON_IsObject(j) || pending || baseline_pending) return false;
    const char *id=string(j,"request_id"),*hash=string(j,"sha256"),*elf=string(j,"elf_sha256"),
        *version=string(j,"version"),*board=string(j,"board");
    const cJSON *sizej=cJSON_GetObjectItemCaseSensitive(j,"size");
    if (!hex(id,32)||!hex(hash,64)||!hex(elf,64)||!version||strlen(version)>31||!board||
        strcmp(board,"waveshare-esp32s3-rlcd-4.2")||!cJSON_IsNumber(sizej)||sizej->valuedouble<1024||
        sizej->valuedouble>0x300000||sizej->valuedouble!=(int)sizej->valuedouble) return false;
    if (!strcmp(id,request_id)) return false; /* Each owner request gets one attempt, including after reboot. */
    char running[65]; running_sha256(running);
    if (!strcmp(elf,running)) { persist(id,elf,"confirmed",""); return false; }
    const esp_partition_t *slot=esp_ota_get_next_update_partition(NULL);
    int size=(int)sizej->valuedouble;
    if (!slot || size>slot->size || !persist(id,elf,"downloading","")) return false;
    char url[400],authorization[140];
    size_t base=strlen(c->endpoint)-strlen("/v1/ingest");
    snprintf(url,sizeof url,"%.*s/v1/firmware/%s",(int)base,c->endpoint,hash);
    esp_http_client_config_t cfg={.url=url,.timeout_ms=10000,.crt_bundle_attach=esp_crt_bundle_attach,
        .disable_auto_redirect=true,.buffer_size=4096};
    esp_http_client_handle_t client=esp_http_client_init(&cfg);
    esp_ota_handle_t handle=0;
    bool writing=false,success=false;
    const char *failure="download_failed";
    uint8_t *buffer=malloc(4096);
    mbedtls_sha256_context sha; mbedtls_sha256_init(&sha);
    uint64_t deadline=millis()+180000;
    if (!client||!buffer) { failure="memory_unavailable"; goto done; }
    snprintf(authorization,sizeof authorization,"Bearer %s",c->token);
    esp_http_client_set_header(client,"Authorization",authorization);
    memset(authorization,0,sizeof authorization);
    esp_task_wdt_reset();
    if (esp_http_client_open(client,0)!=ESP_OK) goto done;
    int64_t length=esp_http_client_fetch_headers(client);
    esp_task_wdt_reset();
    if (esp_http_client_get_status_code(client)!=200 ||
        (length!=size && !(length==0 && esp_http_client_is_chunked_response(client)))) { failure="download_size"; goto done; }
    if (esp_ota_begin(slot,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK) { failure="flash_begin"; goto done; }
    writing=true;
    if (mbedtls_sha256_starts(&sha,0)!=0) goto done;
    int received=0;
    while (received<size && millis()<deadline) {
        int want=size-received<4096?size-received:4096;
        int n=esp_http_client_read(client,(char *)buffer,want);
        esp_task_wdt_reset();
        if (n<=0) goto done;
        if (mbedtls_sha256_update(&sha,buffer,n)!=0||esp_ota_write(handle,buffer,n)!=ESP_OK) { failure="flash_write"; goto done; }
        received+=n;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (received!=size) { failure="download_timeout"; goto done; }
    uint8_t digest[32]; char actual[65];
    if (mbedtls_sha256_finish(&sha,digest)!=0) goto done;
    for (unsigned i=0;i<32;i++) snprintf(actual+i*2,3,"%02x",digest[i]);
    if (strcmp(hash,actual)) { failure="hash_mismatch"; goto done; }
    esp_err_t ended=esp_ota_end(handle); writing=false;
    if (ended!=ESP_OK) { failure="signature_or_image"; goto done; }
    esp_app_desc_t app;
    if (esp_ota_get_partition_description(slot,&app)!=ESP_OK ||
        strncmp(app.project_name,"cabin_monitor",sizeof app.project_name) ||
        strncmp(app.version,version,sizeof app.version)) { failure="image_identity"; goto done; }
    for (unsigned i=0;i<32;i++) snprintf(actual+i*2,3,"%02x",app.app_elf_sha256[i]);
    if (strcmp(elf,actual)) { failure="image_identity"; goto done; }
    if (!persist(id,elf,"booting","")) { failure="state_storage"; goto done; }
    if (esp_ota_set_boot_partition(slot)!=ESP_OK) { failure="boot_selection"; goto done; }
    success=true;
done:
    if (writing) esp_ota_abort(handle);
    if (client) esp_http_client_cleanup(client);
    mbedtls_sha256_free(&sha); free(buffer);
    esp_task_wdt_reset();
    if (!success) { persist(id,elf,"failed",failure); ESP_LOGW(TAG,"Update rejected: %s",failure); }
    return success;
}
