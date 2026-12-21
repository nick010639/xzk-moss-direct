#include "session.h"
#include "audio.h"
#include "oled.h"
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

void follow_quiet(void);
void follow_start(void);
static Settings config;
static _Atomic(const char *) status="boot";
static _Atomic(const char *) last_error="none";
static atomic_bool online,abort_chat,active,rebooting;
static atomic_uint presses;
static atomic_uint reconnect_at;
static atomic_uint retry;
static bool storage_ok;

uint32_t clock_ms(void) { return (uint32_t)(esp_timer_get_time()/1000); }
void state(const char *s) { atomic_store(&status,s); }
bool cancelled(void) { return abort_chat || !online || rebooting; }
void session_pause(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

static void say(const char *s) {
    usb_serial_jtag_write_bytes(s,strlen(s),pdMS_TO_TICKS(80));
}

static bool load(void) {
    nvs_handle_t n;
    if (!storage_ok || nvs_open("pb_direct",NVS_READONLY,&n)!=ESP_OK) return false;
    size_t len=sizeof config;
    bool ok=nvs_get_blob(n,"settings1",&config,&len)==ESP_OK && len==sizeof config;
    nvs_close(n);
    return ok && settings_valid(&config);
}

static void configure(const char *hex) {
    if (active || !storage_ok) { say("BUSY\n"); return; }
    Settings next={0};
    if (!settings_decode(&next,hex)) { say("INVALID\n"); return; }
    rebooting=true;
    nvs_handle_t n;
    bool ok=false;
    if (nvs_open("pb_direct",NVS_READWRITE,&n)==ESP_OK) {
        ok=nvs_set_blob(n,"settings1",&next,sizeof next)==ESP_OK && nvs_commit(n)==ESP_OK;
        nvs_close(n);
    }
    memset(&next,0,sizeof next);
    if (!ok) { rebooting=false; say("STORAGE\n"); return; }
    say("SAVED\n");
    vTaskDelay(pdMS_TO_TICKS(450));
    esp_restart();
}

static void setup(void *arg) {
    char line[960];
    size_t used=0;
    bool overflow=false;
    for (;;) {
        char buf[128];
        int n=usb_serial_jtag_read_bytes(buf,sizeof buf,pdMS_TO_TICKS(50));
        for (int i=0;i<n;i++) {
            char c=buf[i];
            if (c=='\r') continue;
            if (c!='\n') {
                if (used+1<sizeof line && c>0) line[used++]=c;
                else overflow=true;
                continue;
            }
            line[used]=0;
            if (!overflow) {
                if (!strcmp(line,"DIRECT?")) say("PAPERBOT-DIRECT/1\n");
                else if (!strcmp(line,"AUDIO?")) {
                    char summary[144];
                    audio_stats(summary,sizeof summary);
                    say(summary);
                } else if (!strcmp(line,"TRACE?")) {
                    char summary[192];
                    session_stats(summary,sizeof summary);
                    say(summary);
                } else if (!strcmp(line,"NET?")) {
                    char summary[144];
                    network_stats(summary,sizeof summary);
                    say(summary);
                } else if (!strcmp(line,"TEST-DROP")) {
                    // Local USB test only. Cannot initiate a call or arm the next one.
                    say(active && !cancelled() && session_test_drop() ? "TEST-OK\n" : "TEST-BUSY\n");
                } else if (!strcmp(line,"STATE?")) {
                    char summary[120];
                    snprintf(summary,sizeof summary,"STATE %s %u %u %u %u %s\n",
                        atomic_load(&status),(unsigned)online,(unsigned)presses,
                        (unsigned)oled_has_frame(),(unsigned)esp_get_minimum_free_heap_size(),
                        atomic_load(&last_error));
                    say(summary);
                } else if (!strncmp(line,"SET1 ",5)) configure(line+5);
            }
            memset(line,0,sizeof line);
            used=0;
            overflow=false;
        }
    }
}

static void join_again(void) {
    unsigned delay=1000u<<(retry<5?retry:5);
    if (retry<5) retry++;
    reconnect_at=(clock_ms()+delay)|1u;
}
static void wifi_event(void *a,esp_event_base_t base,int32_t id,void *data) {
    if (base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) {
        retry=0;
        reconnect_at=0;
        online=true;
    } else if (base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) {
        online=false;
        if (active) last_error="wifi";
        abort_chat=true;
        join_again();
    }
}

static void controls(void *a) {
    Touch t={0};
    bool following=false;
    for (;;) {
        uint32_t now=clock_ms();
        if (now>1800 && touch_pressed(&t,gpio_get_level(GPIO_NUM_2)!=0,now)) {
            presses++;
            if (active) abort_chat=true;
        }
        unsigned next=reconnect_at;
        if (next && (int32_t)(now-next)>=0 && !online) {
            reconnect_at=0;
            if (esp_wifi_connect()!=ESP_OK) join_again();
        }
        // Only arm the servos after standalone power-up, not during USB setup.
        if (!following && now>2400 && !usb_serial_jtag_is_connected()) {
            follow_start();
            following=true;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

static bool start_wifi(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (!esp_netif_create_default_wifi_sta()) return false;
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,NULL));
    wifi_config_t wifi={0};
    memcpy(wifi.sta.ssid,config.ssid,sizeof wifi.sta.ssid);
    memcpy(wifi.sta.password,config.pass,sizeof wifi.sta.password);
    wifi.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
    if (esp_wifi_set_mode(WIFI_MODE_STA)!=ESP_OK || esp_wifi_set_config(WIFI_IF_STA,&wifi)!=ESP_OK ||
        esp_wifi_start()!=ESP_OK) return false;
    ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(34));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    if (esp_wifi_connect()!=ESP_OK) join_again();
    return true;
}

void app_main(void) {
    // IDF can log the whole HTTP upgrade request on write failure. Never log it.
    esp_log_level_set("*",ESP_LOG_NONE);
    follow_quiet();
    oled_start();
    storage_ok=nvs_flash_init()==ESP_OK;
    usb_serial_jtag_driver_config_t usb=USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb.rx_buffer_size=1536;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    if (xTaskCreate(setup,"setup",4096,NULL,4,NULL)!=pdPASS) { oled_face(FACE_ERROR); return; }
    if (!load()) {
        state(storage_ok ? "setup" : "storage");
        oled_face(storage_ok ? FACE_SETUP : FACE_ERROR);
        return;
    }
    gpio_config_t touch={ .pin_bit_mask=1ULL<<GPIO_NUM_2, .mode=GPIO_MODE_INPUT,
                          .pull_down_en=GPIO_PULLDOWN_ENABLE };
    ESP_ERROR_CHECK(gpio_config(&touch));
    state("wifi");
    oled_face(FACE_WAIT);
    if (!start_wifi() || xTaskCreate(controls,"control",3072,NULL,4,NULL)!=pdPASS) {
        state("startup"); oled_face(FACE_ERROR); return;
    }
    esp_sntp_config_t ntp=ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        2,ESP_SNTP_SERVER_LIST("ntp.aliyun.com","pool.ntp.org"));
    ntp.start=false;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&ntp));
    uint32_t seen=presses, last_sync=0, since=clock_ms();
    bool clock_started=false, was_online=false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(30));
        uint32_t now=clock_ms();
        if (rebooting) continue;
        if (!online) {
            if (was_online) since=now;
            was_online=false;
            state("wifi");
            oled_face(now-since>15000?FACE_ERROR:FACE_WAIT);
            seen=presses;
            continue;
        }
        if (!was_online) { since=now; was_online=true; clock_started=false; }
        if (time(NULL)<1735689600) {
            state("clock");
            oled_face(now-since>15000?FACE_ERROR:FACE_WAIT);
            if (!clock_started || now-last_sync>20000) {
                esp_netif_sntp_start();
                clock_started=true;
                last_sync=now;
            }
            seen=presses;
            continue;
        }
        state("ready");
        oled_face(FACE_IDLE);
        if (seen==presses) continue;
        seen=presses;
        abort_chat=false;
        active=true;
        oled_face(FACE_WAIT);
        state("connect");
        const char *error=session_run(&config);
        active=false;
        if (error && !cancelled()) {
            last_error=error;
            state(error);
            oled_face(FACE_ERROR);
            vTaskDelay(pdMS_TO_TICKS(4000));
        }
        // Never use a second touch or network reconnect to start a new call.
        seen=presses;
    }
}
