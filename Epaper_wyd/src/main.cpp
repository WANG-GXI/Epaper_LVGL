#define ENABLE_GxEPD2_GFX 1
#include <Arduino.h>
#include <WiFi.h>
#include <Audio.h>
#include "time.h" 

#include <GxEPD2_BW.h>
// 移除 U8g2，引入 LVGL
#include <lvgl.h>
#include "GxEPD2_display_selection.h"
#include "GxEPD2_display_selection_added.h"
#include "GxEPD2_display_selection_new_style.h"
#include <Bounce2.h>

#include "driver/i2c.h"
#include "driver/i2s.h"
#include "es8311.h"
#include "esp_heap_caps.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>

#include "SD_MMC.h"
#include "FS.h"

// ================= ⚠️ LVGL 中文字体声明 =================
// 你必须使用 LVGL Font Converter 生成一个包含所需汉字的字体文件
// 命名为 my_font_chinese_16，并在 lv_conf.h 开启对应的宏，或者直接在代码中声明
// extern lv_font_t my_font_chinese_16; 

// SD卡引脚定义
#define SDMMC_CLK_PIN  39
#define SDMMC_D0_PIN   40
#define SDMMC_CMD_PIN  41
#define BOOT_BUTTON_PIN 0 

// ================= API 凭证配置 =================
String baiduApiUrl = "https://aip.baidubce.com/oauth/2.0/token?client_id=t5lSKY2hiTzmMSavCAnlYpIM&client_secret=dUUWecpRz4mak0qsAZYfK2dYQSuXiaMS&grant_type=client_credentials";
String baiduAccessToken = ""; 
String qwenApiKey = "sk-55034d44bbf54b0aabf61c695dedd9ed";  
String qwenApiUrl = "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"; 

// ================= 网络与时间配置 =================
const char* ssid = "DESKTOP";
const char* password = "88888888";
const char* ntpServer = "ntp.aliyun.com"; 
const long  gmtOffset_sec = 8 * 3600;     
const int   daylightOffset_sec = 0;

Audio audio;

// ================= 引脚与系统定义 =================
#define GPIO6_PIN      6
#define BUTTON_PIN     18

#define I2C_SDA        47
#define I2C_SCL        48
#define I2S_MCLK       14
#define I2S_BCLK       15
#define I2S_LRCK       38
#define I2S_DOUT       45
#define I2S_DIN        16
#define PIN_PA_EN      42
#define PIN_PA_CTRL    46

#define I2C_PORT_NUM   I2C_NUM_0
#define I2S_PORT_NUM   I2S_NUM_0
#define SAMPLE_RATE    16000

// ================= 状态机与全局变量 =================
enum SystemMode { MODE_TODO, MODE_POMO };
SystemMode currentMode = MODE_TODO;

Bounce button = Bounce();
Bounce bootButton = Bounce();

es8311_handle_t es8311_dev;
uint8_t *psram_audio_buffer = nullptr;
const size_t MAX_AUDIO_SIZE = 2 * 1024 * 1024;
size_t recorded_size = 0;
bool isRecording = false;
bool longPressHandled = false;
bool bootLongPressHandled = false; 
const unsigned long LONG_PRESS_MS = 600; 

// ================= LVGL 全局对象与变量 =================
static const uint32_t screenWidth  = 200;
static const uint32_t screenHeight = 200;
static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf[screenWidth * screenHeight / 8]; 

lv_obj_t * scr_todo;
lv_obj_t * scr_pomo;
lv_obj_t * lbl_wifi_icon;  // Wi-Fi 图标对象
lv_obj_t * lbl_audio_icon;  // 音乐播放状态图标
// Todo 屏幕元素
lv_obj_t * lbl_date;
lv_obj_t * lbl_ai_msg;
#define MAX_TODOS_PER_PAGE 5   
#define MAX_TOTAL_TODOS 20     
lv_obj_t * lbl_todos[MAX_TODOS_PER_PAGE];
lv_obj_t * lbl_page_indicator;

// 番茄钟屏幕元素
lv_obj_t * lbl_pomo_title;
lv_obj_t * lbl_pomo_time;
lv_obj_t * lbl_pomo_hint;
lv_obj_t * lbl_pomo_sound;

// ================= 番茄钟 & 待办变量 =================
int pomoMinutes = 25;
int pomoSeconds = 0;
unsigned long lastPomoTick = 0;
const char* bgSounds[] = {"/rain.mp3", "/white.mp3", "SILENCE"};
int currentSoundIdx = 2; 

struct TodoItem {
    String task;
    String deadline; 
    bool isDone;     
    bool isAlarmed;
};
TodoItem todoList[MAX_TOTAL_TODOS];
int todoCount = 0;
int currentPage = 0; 
String currentAiMessage = "你好,按住按钮安排待办~"; 
unsigned long lastTimeCheck = 0;
TaskHandle_t audioTaskHandle; 

// ================= 函数声明 =================
void connectWiFi();
void syncTime();
String getCurrentDateString();
String getCurrentShortTime();
void init_i2c();
void init_es8311();
void init_i2s();
void init_sd();
void setup_i2s_for_mode(bool is_online_mp3);
void getBaiduToken();
String audioToText(uint8_t* audioData, size_t size);
String askAI(String userInput);
void parseAndRefreshUI(String jsonStr);
void checkAlarms();
void playTTS(String text);
String urlEncode(String str);
void audioTask(void *pvParameters);
String searchMusicUrl(String keyword);

// LVGL UI 声明
void init_lvgl_display();
void build_ui();
void switch_to_todo_mode();
void switch_to_pomo_mode();
void updateTodoListUI();
void updateAITextUI(String text);

String systemPrompt = "你是一个智能桌面助手。请根据用户的语音安排，判断意图并严格返回JSON(不要Markdown)。今天日期：" + getCurrentDateString() + "。"
                      "1. 如果是安排待办，格式：{\"action\":\"todo\",\"ai_reply\":\"已为您添加待办~\",\"todos\":[{\"task\":\"拿快递\",\"deadline\":\"04-03 18:30\"}]}"
                      "2. 如果是点歌/听音乐，请提取歌手或歌名，格式：{\"action\":\"music\",\"ai_reply\":\"正在为您搜索歌曲...\",\"keyword\":\"周杰伦 稻香\"}";

// ================= LVGL 墨水屏底层桥接 =================
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    uint16_t w = (area->x2 - area->x1 + 1);
    uint16_t h = (area->y2 - area->y1 + 1);

    display.setPartialWindow(area->x1, area->y1, w, h);
    display.firstPage();
    do {
        for (int16_t y = area->y1; y <= area->y2; y++) {
            for (int16_t x = area->x1; x <= area->x2; x++) {
                // LVGL 单色模式：0为黑，1为白
                bool isBlack = lv_color_to1(*color_p) == 0; 
                display.drawPixel(x, y, isBlack ? GxEPD_BLACK : GxEPD_WHITE);
                color_p++;
            }
        }
    } while (display.nextPage());

    lv_disp_flush_ready(disp);
}

void init_lvgl_display() {
    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf, NULL, screenWidth * screenHeight / 8);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = screenWidth;
    disp_drv.ver_res = screenHeight;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
}

// ================= LVGL 界面构建 =================
void build_ui() {
    // ----------------- 屏幕 1：待办事项 -----------------
    scr_todo = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_todo, lv_color_white(), 0);

    lbl_date = lv_label_create(scr_todo);
    lv_obj_set_style_text_font(lbl_date, &my_font_chinese_16, 0);
    lv_obj_align(lbl_date, LV_ALIGN_TOP_LEFT, 5, 5);
// 1. 音乐图标 (放在最右边，坐标 -5)
    lbl_audio_icon = lv_label_create(scr_todo);
    lv_obj_set_style_text_font(lbl_audio_icon, &lv_font_montserrat_14, 0);
    lv_label_set_text(lbl_audio_icon, ""); // 初始为空，播放时再显示
    lv_obj_align(lbl_audio_icon, LV_ALIGN_TOP_RIGHT, -5, 5);

    // 2. WiFi 图标 (往左挪，坐标 -25)
    lbl_wifi_icon = lv_label_create(scr_todo);
    lv_obj_set_style_text_font(lbl_wifi_icon, &lv_font_montserrat_14, 0);
    lv_label_set_text(lbl_wifi_icon, LV_SYMBOL_WIFI);
    lv_obj_align(lbl_wifi_icon, LV_ALIGN_TOP_RIGHT, -25, 5);

    lbl_ai_msg = lv_label_create(scr_todo);
    lv_obj_set_style_text_font(lbl_ai_msg, &my_font_chinese_16, 0);
    lv_obj_set_width(lbl_ai_msg, 190);
    lv_label_set_long_mode(lbl_ai_msg, LV_LABEL_LONG_WRAP); // 自动换行
    lv_obj_align(lbl_ai_msg, LV_ALIGN_TOP_LEFT, 5, 30);

    // 分割线 (使用空白容器模拟)
    lv_obj_t * line1 = lv_obj_create(scr_todo);
    lv_obj_set_size(line1, 200, 2);
    lv_obj_set_style_bg_color(line1, lv_color_black(), 0);
    lv_obj_set_style_border_width(line1, 0, 0);
    lv_obj_align(line1, LV_ALIGN_TOP_MID, 0, 50);

    // 初始化待办列表 Label
    int y_offset = 60;
    for(int i=0; i<MAX_TODOS_PER_PAGE; i++) {
        lbl_todos[i] = lv_label_create(scr_todo);
        lv_obj_set_style_text_font(lbl_todos[i], &my_font_chinese_16, 0);
        lv_obj_set_width(lbl_todos[i], 190);
        lv_label_set_long_mode(lbl_todos[i], LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_align(lbl_todos[i], LV_ALIGN_TOP_LEFT, 5, y_offset);
        lv_label_set_text(lbl_todos[i], ""); 
        y_offset += 22;
    }

    lbl_page_indicator = lv_label_create(scr_todo);
    lv_obj_set_style_text_font(lbl_page_indicator, &my_font_chinese_16, 0);
    lv_obj_align(lbl_page_indicator, LV_ALIGN_BOTTOM_RIGHT, -5, -5);
    lv_label_set_text(lbl_page_indicator, "");

    // ----------------- 屏幕 2：番茄钟 -----------------
    scr_pomo = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_pomo, lv_color_white(), 0);

    lbl_pomo_title = lv_label_create(scr_pomo);
    lv_obj_set_style_text_font(lbl_pomo_title, &my_font_chinese_16, 0);
    lv_label_set_text(lbl_pomo_title, "- 番茄专注中 -");
    lv_obj_align(lbl_pomo_title, LV_ALIGN_TOP_MID, 0, 20);

    lbl_pomo_time = lv_label_create(scr_pomo);
    lv_obj_set_style_text_font(lbl_pomo_time, &lv_font_montserrat_48, 0); // 使用自带大字体
    lv_label_set_text(lbl_pomo_time, "25:00");
    lv_obj_align(lbl_pomo_time, LV_ALIGN_CENTER, 0, -10);

    lv_obj_t * line2 = lv_obj_create(scr_pomo);
    lv_obj_set_size(line2, 160, 2);
    lv_obj_set_style_bg_color(line2, lv_color_black(), 0);
    lv_obj_set_style_border_width(line2, 0, 0);
    lv_obj_align(line2, LV_ALIGN_CENTER, 0, 30);

    lbl_pomo_hint = lv_label_create(scr_pomo);
    lv_obj_set_style_text_font(lbl_pomo_hint, &my_font_chinese_16, 0);
    lv_label_set_text(lbl_pomo_hint, "短按:切环境音 | 长按:退出");
    lv_obj_align(lbl_pomo_hint, LV_ALIGN_BOTTOM_MID, 0, -30);

    lbl_pomo_sound = lv_label_create(scr_pomo);
    lv_obj_set_style_text_font(lbl_pomo_sound, &my_font_chinese_16, 0);
    lv_label_set_text(lbl_pomo_sound, "当前声音: 无");
    lv_obj_align(lbl_pomo_sound, LV_ALIGN_BOTTOM_MID, 0, -10);
}

// ================= 初始化 =================
void setup() {
    Serial.begin(115200);
    
    pinMode(GPIO6_PIN, OUTPUT); 
    digitalWrite(GPIO6_PIN, LOW); 

    pinMode(BUTTON_PIN, INPUT_PULLUP);
    button.attach(BUTTON_PIN);
    button.interval(20);

    bootButton.attach(BOOT_BUTTON_PIN, INPUT_PULLUP);
    bootButton.interval(20);

    psram_audio_buffer = (uint8_t *)heap_caps_malloc(MAX_AUDIO_SIZE, MALLOC_CAP_SPIRAM);

    init_sd(); 
    connectWiFi();
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    syncTime();

    pinMode(PIN_PA_EN, OUTPUT);
    digitalWrite(PIN_PA_EN, LOW);
    pinMode(PIN_PA_CTRL, OUTPUT);
    digitalWrite(PIN_PA_CTRL, HIGH); 
    
    init_i2c();
    init_es8311();
    init_i2s();

    audio.setPinout(I2S_BCLK, I2S_LRCK, I2S_DOUT);
    audio.setVolume(21); 

    // 初始化墨水屏底层与 LVGL
    display.init(115200, true, 2, false);
    display.setRotation(2); 
    display.fillScreen(GxEPD_WHITE);
    display.display(false); // 全局洗屏一次
    
    init_lvgl_display();
    build_ui();

    xTaskCreatePinnedToCore(
        audioTask, "AudioTask", 8192, NULL, 5, &audioTaskHandle, 0
    );

    // 载入默认的 Todo 界面
    switch_to_todo_mode();
    Serial.println("System Ready.");
}

void init_sd() {
    SD_MMC.setPins(SDMMC_CLK_PIN, SDMMC_CMD_PIN, SDMMC_D0_PIN);
    if (!SD_MMC.begin("/sdcard", true)) { 
        Serial.println("SD 卡挂载失败!");
    } else {
        Serial.println("SD 卡加载成功!");
    }
}

// ================= 主循环 =================
void loop() {
    button.update();
    bootButton.update();
    
    // 维持 LVGL 心跳
    lv_timer_handler();
    delay(5);

    // --- IO0 (Boot按键) 状态机处理 ---
    if (bootButton.fell()) {
        bootLongPressHandled = false;
    }

    if (bootButton.read() == LOW && bootButton.currentDuration() >= 1000 && !bootLongPressHandled) {
        bootLongPressHandled = true;
        audio.stopSong(); 
        
        if (currentMode == MODE_TODO) {
            switch_to_pomo_mode();
        } else {
            switch_to_todo_mode();
        }
    }

    if (bootButton.rose() && !bootLongPressHandled) {
        if (currentMode == MODE_POMO) {
            currentSoundIdx = (currentSoundIdx + 1) % 3;
            audio.stopSong();
            if (currentSoundIdx != 2) {
                setup_i2s_for_mode(true); 
                audio.connecttoFS(SD_MMC, bgSounds[currentSoundIdx]);
            }
            // LVGL 自动处理局部刷新
            String soundStr = String("当前声音: ") + (currentSoundIdx == 2 ? "无" : bgSounds[currentSoundIdx]);
            lv_label_set_text(lbl_pomo_sound, soundStr.c_str());
        }
    }

    // ================= 分支：待办模式 =================
    if (currentMode == MODE_TODO) {
        if (millis() - lastTimeCheck > 5000) {
            checkAlarms();
            // 每 5 秒检查一次网络状态并更新图标
            if (WiFi.status() == WL_CONNECTED) {
                lv_label_set_text(lbl_wifi_icon, LV_SYMBOL_WIFI); // 连网时显示 WiFi 图标
            } else {
                lv_label_set_text(lbl_wifi_icon, LV_SYMBOL_WARNING); // 断网时显示警告图标 ⚠
            }
            if (audio.isRunning()) {
                lv_label_set_text(lbl_audio_icon, LV_SYMBOL_AUDIO);
            } else {
                lv_label_set_text(lbl_audio_icon, ""); // 停止播放时隐藏图标
            }
            lastTimeCheck = millis();
        }

        if (button.fell()) { 
            longPressHandled = false; 
            audio.stopSong(); 
        }

        if (button.read() == LOW) {
            if (button.currentDuration() >= LONG_PRESS_MS && !longPressHandled) {
                longPressHandled = true; 
                setup_i2s_for_mode(false); 
                isRecording = true;
                recorded_size = 0;
                updateAITextUI("正在倾听你的安排..."); 
            }

            if (isRecording) {
                size_t bytes_transferred = 0;
                if (recorded_size + 1024 <= MAX_AUDIO_SIZE) {
                    i2s_read(I2S_PORT_NUM, psram_audio_buffer + recorded_size, 1024, &bytes_transferred, portMAX_DELAY);
                    recorded_size += bytes_transferred;
                }
            }
        }

        if (button.rose()) {
            if (longPressHandled) {
                isRecording = false;
                updateAITextUI("正在思考并整理..."); 
                
                String userText = audioToText(psram_audio_buffer, recorded_size);
                if (userText != "") {
                    String aiJsonReply = askAI(userText);
                    parseAndRefreshUI(aiJsonReply);
                } else {
                    updateAITextUI("没听清，请重试~");
                }
            } else {
                if (todoCount > MAX_TODOS_PER_PAGE) {
                    int maxPage = (todoCount - 1) / MAX_TODOS_PER_PAGE;
                    currentPage++;
                    if (currentPage > maxPage) {
                        currentPage = 0; 
                    }
                    updateTodoListUI(); 
                }
            }
        }
    } 
    // ================= 分支：番茄钟模式 =================
    else if (currentMode == MODE_POMO) {
        if (millis() - lastPomoTick >= 1000) {
            lastPomoTick = millis();
            
            if (pomoSeconds == 0) {
                if (pomoMinutes > 0) {
                    pomoMinutes--;
                    pomoSeconds = 59;
                    // LVGL 自动处理数字变动的局部刷新
                    lv_label_set_text_fmt(lbl_pomo_time, "%02d:%02d", pomoMinutes, pomoSeconds);
                    lv_obj_invalidate(lbl_pomo_time); // 强制刷整块区域防残留
                } else {
                    switch_to_todo_mode();
                    playTTS("专注时间结束，休息一下吧。");
                }
            } else {
                pomoSeconds--;
                // 仅为了防止墨水屏高频闪烁，秒数变化时我们不刷新 UI
                // 只有分钟变化时才更新墨水屏，但在后台数据是正常倒计时的
            }
        }
    }
}

// ================= 界面控制方法 =================
void switch_to_todo_mode() {
    currentMode = MODE_TODO;
    lv_label_set_text(lbl_date, getCurrentDateString().c_str());
    updateAITextUI(currentAiMessage);
    updateTodoListUI();
    lv_scr_load(scr_todo); // 切换屏幕，LVGL 会自动全刷
}

void switch_to_pomo_mode() {
    currentMode = MODE_POMO;
    pomoMinutes = 25; 
    pomoSeconds = 0;
    currentSoundIdx = 2; 
    
    lv_label_set_text(lbl_pomo_time, "25:00");
    lv_label_set_text(lbl_pomo_sound, "当前声音: 无");
    lv_scr_load(scr_pomo); // 切换屏幕
    lastPomoTick = millis();
}

void updateAITextUI(String text) {
    currentAiMessage = text;
    lv_label_set_text(lbl_ai_msg, ("AI: " + text).c_str());
}

void updateTodoListUI() {
    int startIndex = currentPage * MAX_TODOS_PER_PAGE;
    int endIndex = startIndex + MAX_TODOS_PER_PAGE;
    if (endIndex > todoCount) endIndex = todoCount; 

    // 1. 遍历所有 Label：清空文本，并强制重置为默认样式（透明底、黑字）
    for(int i=0; i<MAX_TODOS_PER_PAGE; i++) {
        lv_label_set_text(lbl_todos[i], "");
        
        // 恢复默认的样式
        lv_obj_set_style_bg_opa(lbl_todos[i], LV_OPA_TRANSP, 0);       // 背景透明
        lv_obj_set_style_text_color(lbl_todos[i], lv_color_black(), 0);  // 文字变黑
        lv_obj_set_style_pad_all(lbl_todos[i], 0, 0);                  // 去除内边距
    }

    // 2. 填充数据，并根据完成状态动态修改样式
    int uiIndex = 0;
    for (int i = startIndex; i < endIndex; i++) {
        String line = String(i + 1) + ". " + todoList[i].task + " (" + todoList[i].deadline + ")";
        lv_label_set_text(lbl_todos[uiIndex], line.c_str());

        if (todoList[i].isDone) {
            // [核心修改] 如果任务已完成 -> 黑底白字反色高亮
            lv_obj_set_style_bg_opa(lbl_todos[uiIndex], LV_OPA_COVER, 0);       // 开启背景填充 (100%不透明)
            lv_obj_set_style_bg_color(lbl_todos[uiIndex], lv_color_black(), 0); // 背景涂黑
            lv_obj_set_style_text_color(lbl_todos[uiIndex], lv_color_white(), 0); // 文字反白
            
            // 为了美观，给黑底左右增加 5 像素的内边距，让高亮色块看起来更舒展
            lv_obj_set_style_pad_left(lbl_todos[uiIndex], 5, 0);
            lv_obj_set_style_pad_right(lbl_todos[uiIndex], 5, 0);
        }
        
        uiIndex++;
    }

    // 3. 更新页码指示器
    if (todoCount > MAX_TODOS_PER_PAGE) {
        int maxPage = (todoCount - 1) / MAX_TODOS_PER_PAGE;
        String pageIndicator = String(currentPage + 1) + "/" + String(maxPage + 1);
        lv_label_set_text(lbl_page_indicator, pageIndicator.c_str());
    } else {
        lv_label_set_text(lbl_page_indicator, "");
    }
}

// ================= AI 解析逻辑 =================
void parseAndRefreshUI(String jsonStr) {
    DynamicJsonDocument doc(2048);
    DeserializationError error = deserializeJson(doc, jsonStr);
    
    if (error) {
        updateAITextUI("抱歉，理解指令时出错了。");
        return;
    }

    String action = doc["action"].as<String>();
    updateAITextUI(doc["ai_reply"].as<String>());

    if (action == "music") {
        String keyword = doc["keyword"].as<String>();
        String mp3Url = searchMusicUrl(keyword); 
        
        if (mp3Url != "") {
            setup_i2s_for_mode(true); 
            audio.stopSong();
            audio.connecttohost(mp3Url.c_str());
            updateAITextUI("正在播放: " + keyword);
        } else {
            playTTS("抱歉，API未能找到对应的歌曲直链。");
            updateAITextUI("未找到歌曲直链");
        }
    } 
    else if (action == "todo") {
        JsonArray todos = doc["todos"].as<JsonArray>();
        for (JsonObject t : todos) {
            if (todoCount >= MAX_TOTAL_TODOS) {
                for (int j = 0; j < MAX_TOTAL_TODOS - 1; j++) {
                    todoList[j] = todoList[j + 1];
                }
                todoCount = MAX_TOTAL_TODOS - 1; 
            }
            todoList[todoCount].task = t["task"].as<String>();
            todoList[todoCount].deadline = t["deadline"].as<String>();
            todoList[todoCount].isDone = false; 
            todoList[todoCount].isAlarmed = false; 
            todoCount++;
        }
        
        if (todoCount > 0) {
            currentPage = (todoCount - 1) / MAX_TODOS_PER_PAGE;
        }
        updateTodoListUI();
    }
}

// ================= 时间与网络底层 (原样保留) =================
void checkAlarms() {
    if (todoCount == 0) return;
    String nowTime = getCurrentShortTime();
    bool needRefreshScreen = false;

    for (int i = 0; i < todoCount; i++) {
        if (nowTime == todoList[i].deadline && !todoList[i].isAlarmed) {
            todoList[i].isAlarmed = true; 
            todoList[i].isDone = true; 
            needRefreshScreen = true;  
            playTTS("提醒您，关于 " + todoList[i].task + " 的时间到了！");
        }
    }
    if (needRefreshScreen) updateTodoListUI();
}

String askAI(String userInput) {
    HTTPClient http;
    http.begin(qwenApiUrl);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Authorization", "Bearer " + qwenApiKey);
    DynamicJsonDocument doc(2048);
    doc["model"] = "qwen-turbo"; 
    JsonArray messages = doc.createNestedArray("messages");
    JsonObject msg1 = messages.createNestedObject();
    msg1["role"] = "system"; msg1["content"] = systemPrompt;
    JsonObject msg2 = messages.createNestedObject();
    msg2["role"] = "user"; msg2["content"] = userInput;

    String requestBody;
    serializeJson(doc, requestBody);
    int httpCode = http.POST(requestBody);
    String aiReply = "";

    if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        DynamicJsonDocument resp(2048);
        deserializeJson(resp, payload);
        aiReply = resp["choices"][0]["message"]["content"].as<String>();
        aiReply.replace("```json\n", "");
        aiReply.replace("```", "");
    }
    http.end();
    return aiReply;
}

void syncTime() {
    struct tm timeinfo;
    Serial.print("Syncing Time...");
    while (!getLocalTime(&timeinfo)) { delay(1000); Serial.print("."); }
    Serial.println(" OK!");
}

String getCurrentDateString() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) return "时间未同步";
    char dateStr[32];
    const char* weekdays[] = {"日", "一", "二", "三", "四", "五", "六"};
    sprintf(dateStr, "%02d月%02d日 星期%s", timeinfo.tm_mon + 1, timeinfo.tm_mday, weekdays[timeinfo.tm_wday]);
    return String(dateStr);
}

String getCurrentShortTime() {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) return "";
    char timeStr[16];
    sprintf(timeStr, "%02d-%02d %02d:%02d", timeinfo.tm_mon + 1, timeinfo.tm_mday, timeinfo.tm_hour, timeinfo.tm_min);
    return String(timeStr);
}

void connectWiFi() {
    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) { delay(500); }
}

void init_i2c() {
    i2c_config_t i2c_conf = {
        .mode = I2C_MODE_MASTER, .sda_io_num = I2C_SDA, .scl_io_num = I2C_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE, .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master = { .clk_speed = 100000 }
    };
    i2c_param_config(I2C_PORT_NUM, &i2c_conf);
    i2c_driver_install(I2C_PORT_NUM, i2c_conf.mode, 0, 0, 0);
}

void init_es8311() {
    es8311_dev = es8311_create(I2C_PORT_NUM, ES8311_ADDRESS_0); 
    es8311_clock_config_t clk_cfg = {
        .mclk_inverted = false, .sclk_inverted = false, .mclk_from_mclk_pin = true,
        .mclk_frequency = SAMPLE_RATE * 256, .sample_frequency = SAMPLE_RATE
    };
    es8311_init(es8311_dev, &clk_cfg, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16);
    es8311_microphone_config(es8311_dev, false); 
    es8311_microphone_gain_set(es8311_dev, ES8311_MIC_GAIN_30DB); 
    es8311_voice_volume_set(es8311_dev, 75, NULL); 
}

void init_i2s() { setup_i2s_for_mode(false); }

void setup_i2s_for_mode(bool is_online_mp3) {
    i2s_driver_uninstall(I2S_PORT_NUM); 
    i2s_config_t i2s_config = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX),
        .sample_rate = 16000, .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = is_online_mp3 ? I2S_CHANNEL_FMT_RIGHT_LEFT : I2S_CHANNEL_FMT_ONLY_LEFT, 
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1, .dma_buf_count = 8, .dma_buf_len = 1024,
        .use_apll = true, .tx_desc_auto_clear = true
    };
    i2s_pin_config_t pin_config = {
        .mck_io_num = I2S_MCLK, .bck_io_num = I2S_BCLK, .ws_io_num = I2S_LRCK,
        .data_out_num = I2S_DOUT, .data_in_num = I2S_DIN
    };
    i2s_driver_install(I2S_PORT_NUM, &i2s_config, 0, NULL);
    i2s_set_pin(I2S_PORT_NUM, &pin_config);
}

void getBaiduToken() {
    if (baiduAccessToken != "") return;
    HTTPClient http;
    http.begin(baiduApiUrl);
    if (http.GET() == HTTP_CODE_OK) {
        String payload = http.getString();
        DynamicJsonDocument doc(2048);
        deserializeJson(doc, payload);
        baiduAccessToken = doc["access_token"].as<String>();
    }
    http.end();
}

String audioToText(uint8_t* audioData, size_t size) {
    if (baiduAccessToken == "") getBaiduToken();
    HTTPClient http;
    String sttUrl = "http://vop.baidu.com/server_api?cuid=esp32_device&token=" + baiduAccessToken + "&dev_pid=1537";
    http.begin(sttUrl);
    http.addHeader("Content-Type", "audio/pcm;rate=16000"); 
    int httpCode = http.POST(audioData, size);
    String resultText = "";
    if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        DynamicJsonDocument doc(1024);
        deserializeJson(doc, payload);
        if (doc["err_no"] == 0) resultText = doc["result"][0].as<String>();
    }
    http.end();
    return resultText;
}

String urlEncode(String str) {
    String encodedString = "";
    for (int i = 0; i < str.length(); i++){
        char c = str.charAt(i);
        if (c == ' ') encodedString += '+'; 
        else if (isalnum(c)) encodedString += c; 
        else {
            char code1 = (c & 0xf) + '0'; if ((c & 0xf) > 9) code1 = (c & 0xf) - 10 + 'A';
            c = (c >> 4) & 0xf;
            char code0 = c + '0'; if (c > 9) code0 = c - 10 + 'A';
            encodedString += '%'; encodedString += code0; encodedString += code1;
        }
    }
    return encodedString;
}

void playTTS(String text) {
    if (baiduAccessToken == "") getBaiduToken();
    String per = "0"; 
    String ttsUrl = "http://tsn.baidu.com/text2audio?tex=" + urlEncode(text) + "&lan=zh&cuid=esp32_device&ctp=1&tok=" + baiduAccessToken + "&per=" + per;
    setup_i2s_for_mode(true); 
    audio.stopSong();
    audio.connecttohost(ttsUrl.c_str());
}

String searchMusicUrl(String keyword) {
    HTTPClient http;
    String searchUrl = "https://api.yaohud.cn/api/music/qq_plus?key=nti7m4oLY7Mw2yS6trO&msg=" + urlEncode(keyword)+"&n=1&size=mp3&cookie=&type=";
    http.begin(searchUrl);
    http.setTimeout(10000); 
    int httpCode = http.GET(); 
    String mp3Link = "";
    if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        DynamicJsonDocument doc(4096); 
        if (!deserializeJson(doc, payload) && doc["code"] == 200 && doc.containsKey("data")) {
            mp3Link = doc["data"]["musicurl"].as<String>(); 
        }
    }
    http.end();
    return mp3Link;
}

void audioTask(void *pvParameters) {
    while (true) {
        audio.loop(); 
        vTaskDelay(2 / portTICK_PERIOD_MS); 
    }
}