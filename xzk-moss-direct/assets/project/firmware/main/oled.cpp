#include "oled.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "face_renderer.h"

namespace {
constexpr char TAG[] = "paperbot_oled";
constexpr uint8_t INIT[] = {0x00,0xae,0xd5,0x80,0xa8,0x3f,0xd3,0x00,0x40,
    0x8d,0x14,0x20,0x00,0xa1,0xc8,0xda,0x12,0x81,0x7f,0xd9,0xf1,
    0xdb,0x40,0xa4,0xa6,0xaf};
constexpr uint8_t FRAME_WINDOW[] = {0x00,0x21,0,127,0x22,0,7};
std::atomic<TickType_t> last_playback{0};
std::atomic<bool> frame_written{false};
std::atomic<Face> status{FACE_SETUP};

i2c_master_dev_handle_t find_panel(i2c_master_bus_handle_t bus) {
    constexpr uint16_t addresses[] = {0x3c, 0x3d};
    for (const auto address : addresses) {
        if (i2c_master_probe(bus,address,25)!=ESP_OK) continue;
        i2c_device_config_t config{};
        config.dev_addr_length=I2C_ADDR_BIT_LEN_7;
        config.device_address=address;
        config.scl_speed_hz=400000;
        i2c_master_dev_handle_t panel=nullptr;
        if (i2c_master_bus_add_device(bus,&config,&panel)!=ESP_OK) continue;
        if (i2c_master_transmit(panel,INIT,sizeof(INIT),100)==ESP_OK) return panel;
        i2c_master_bus_rm_device(panel);
    }
    return nullptr;
}

void refresh(void *) {
    i2c_master_bus_config_t config{};
    config.i2c_port=I2C_NUM_0;
    config.sda_io_num=GPIO_NUM_0;
    config.scl_io_num=GPIO_NUM_1;
    config.clk_source=I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt=7;
    config.flags.enable_internal_pullup=true;
    i2c_master_bus_handle_t bus=nullptr;
    if (i2c_new_master_bus(&config,&bus)!=ESP_OK) {
        ESP_LOGW(TAG,"OLED I2C bus unavailable");
        vTaskDelete(nullptr);
        return;
    }

    i2c_master_dev_handle_t panel=nullptr;
    static RobotFace::Frame previous{};
    static std::array<uint8_t,1025> packet{};
    packet[0]=0x40;
    bool warned=false;
    unsigned phase=0;
    for (;;) {
        if (!panel) {
            panel=find_panel(bus);
            if (!panel) {
                if (!warned) ESP_LOGW(TAG,"OLED not responding; retrying");
                warned=true;
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
        }

        TickType_t recent=last_playback.load(std::memory_order_relaxed);
        bool speaking=recent && xTaskGetTickCount()-recent < pdMS_TO_TICKS(200);
        using M=RobotFace::Mode;
        auto s=status.load();
        auto mode=s==FACE_ERROR ? M::Error : s==FACE_SETUP ? M::Search :
            s==FACE_WAIT ? M::Thinking : s==FACE_LISTEN ? (speaking ? M::Speaking : M::Listening) : M::Idle;
        auto frame=RobotFace::Render(mode,phase++,false);
        if (s==FACE_LISTEN) {
            for (int y=58;y<=60;y++) RobotFace::Line(frame,51,y,76,y);
        } else if (s==FACE_WAIT) {
            for (unsigned i=0;i<1+(phase/2)%3;i++) RobotFace::Ellipse(frame,54+i*10,59,2,2,true);
        }
        bool ready=frame_written.load(std::memory_order_relaxed);
        if (!ready || frame!=previous) {
            std::copy(frame.begin(),frame.end(),packet.begin()+1);
            bool sent=i2c_master_transmit(panel,FRAME_WINDOW,sizeof(FRAME_WINDOW),100)==ESP_OK &&
                i2c_master_transmit(panel,packet.data(),packet.size(),100)==ESP_OK;
            frame_written.store(sent,std::memory_order_relaxed);
            if (sent) {
                previous=frame;
                warned=false;
                if (!ready) ESP_LOGI(TAG,"OLED frame written");
            } else {
                i2c_master_bus_rm_device(panel);
                panel=nullptr;
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}
} // namespace

void oled_start(void) {
    if (xTaskCreate(refresh,"paperbot_oled",4096,nullptr,2,nullptr)!=pdPASS)
        ESP_LOGW(TAG,"OLED task unavailable");
}

void oled_note_playback(void) {
    last_playback.store(xTaskGetTickCount(),std::memory_order_relaxed);
}

void oled_face(Face value) { status.store(value); }

bool oled_has_frame(void) {
    return frame_written.load(std::memory_order_relaxed);
}
