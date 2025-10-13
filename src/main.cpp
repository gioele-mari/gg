#include "core/main_menu.h"
#include "core/powerSave.h"
#include "core/serial_commands/cli.h"
#include "core/utils.h"
#include "esp32-hal-psram.h"
#include "esp_task_wdt.h"
#include <functional>
#include <globals.h>
#include <string>
#include <vector>

io_expander ioExpander;
BruceConfig bruceConfig;
BruceConfigPins bruceConfigPins;
SerialCli serialCli;
StartupApp startupApp;
MainMenu mainMenu;
SPIClass sdcardSPI;

#ifdef USE_HSPI_PORT
SPIClass CC_NRF_SPI(VSPI);
#else
SPIClass CC_NRF_SPI(HSPI);
#endif

// Navigation Variables
volatile bool NextPress = false;
volatile bool PrevPress = false;
volatile bool UpPress = false;
volatile bool DownPress = false;
volatile bool SelPress = false;
volatile bool EscPress = false;
volatile bool AnyKeyPress = false;
volatile bool NextPagePress = false;
volatile bool PrevPagePress = false;
volatile bool LongPress = false;
volatile bool SerialCmdPress = false;
volatile int forceMenuOption = -1;
volatile uint8_t menuOptionType = 0;
String menuOptionLabel = "";

#ifdef HAS_ENCODER_LED
volatile int EncoderLedChange = 0;
#endif

TouchPoint touchPoint;
keyStroke KeyStroke;
TaskHandle_t xHandle;

/*********************************************************************
 **  Task: taskInputHandler
 *********************************************************************/
void __attribute__((weak)) taskInputHandler(void *parameter) {
    auto timer = millis();
    while (true) {
        checkPowerSaveTime();

        // Sometimes this task runs 2+ times before loopTask
        // If AnyKeyPress is false or stale (>75ms), reset navigation
        if (!AnyKeyPress || millis() - timer > 75) {
            NextPress = PrevPress = UpPress = DownPress = SelPress = EscPress = false;
            AnyKeyPress = SerialCmdPress = NextPagePress = PrevPagePress = false;
            touchPoint.pressed = false;
            touchPoint.Clear();

#ifndef USE_TFT_eSPI_TOUCH
            InputHandler();
#endif
            timer = millis();
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// Public Global Variables
unsigned long previousMillis = millis();
int prog_handler; // 0 - Flash, 1 - LittleFS, 3 - Download
String cachedPassword = "";
bool interpreter_start = false;
bool sdcardMounted = false;
bool gpsConnected = false;

// Wi-Fi Globals
bool wifiConnected = false;
bool isWebUIActive = false;
String wifiIP;
bool BLEConnected = false;
bool returnToMenu;
bool isSleeping = false;
bool isScreenOff = false;
bool dimmer = false;
char timeStr[10];
time_t localTime;
struct tm *timeInfo;

#if defined(HAS_RTC)
cplus_RTC _rtc;
RTC_TimeTypeDef _time;
RTC_DateTypeDef _date;
bool clock_set = true;
#else
ESP32Time rtc;
bool clock_set = false;
#endif

std::vector<Option> options;

// Screen-related globals
#if defined(HAS_SCREEN)
tft_logger tft = tft_logger();
TFT_eSprite sprite = TFT_eSprite(&tft);
TFT_eSprite draw = TFT_eSprite(&tft);
volatile int tftWidth = TFT_HEIGHT;

#ifdef HAS_TOUCH
volatile int tftHeight = TFT_WIDTH - 20; // space for touch footer
#else
volatile int tftHeight = TFT_WIDTH;
#endif

#else
tft_logger tft;
SerialDisplayClass &sprite = tft;
SerialDisplayClass &draw = tft;
volatile int tftWidth = VECTOR_DISPLAY_DEFAULT_HEIGHT;
volatile int tftHeight = VECTOR_DISPLAY_DEFAULT_WIDTH;
#endif

#include "core/display.h"
#include "core/led_control.h"
#include "core/mykeyboard.h"
#include "core/sd_functions.h"
#include "core/serialcmds.h"
#include "core/settings.h"
#include "core/wifi/wifi_common.h"
#include "modules/bjs_interpreter/interpreter.h"
#include "modules/others/audio.h"
#include <Wire.h>

/*********************************************************************
 **  Function: begin_storage
 **  Configures LittleFS and SD storage
 *********************************************************************/
void begin_storage() {
    if (!LittleFS.begin(true)) {
        LittleFS.format();
        LittleFS.begin();
    }

    bool checkFS = setupSdCard();
    bruceConfig.fromFile(checkFS);
    bruceConfigPins.fromFile(checkFS);
}

/*********************************************************************
 **  Weak GPIO setup functions (to be overridden)
 *********************************************************************/
void _setup_gpio() __attribute__((weak));
void _setup_gpio() {}

void _post_setup_gpio() __attribute__((weak));
void _post_setup_gpio() {}

/*********************************************************************
 **  Function: begin_tft
 **  Initializes TFT display
 *********************************************************************/
void begin_tft() {
    tft.setRotation(bruceConfig.rotation);
    tft.invertDisplay(bruceConfig.colorInverted);
    tft.setRotation(bruceConfig.rotation);

    tftWidth = tft.width();

#ifdef HAS_TOUCH
    tftHeight = tft.height() - 20;
#else
    tftHeight = tft.height();
#endif

    resetTftDisplay();
    setBrightness(bruceConfig.bright, false);
}

/*********************************************************************
 **  Function: boot_screen
 **  Draws static boot screen
 *********************************************************************/
void boot_screen() {
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FM);
    tft.drawPixel(0, 0, bruceConfig.bgColor);
    tft.drawCentreString("GM", tftWidth / 2, 10, 1);
    tft.setTextSize(FP);
    tft.drawCentreString(BRUCE_VERSION, tftWidth / 2, 25, 1);
    tft.setTextSize(FM);
    tft.drawCentreString("GM", tftWidth / 2, tftHeight + 2, 1);
}

/*********************************************************************
 **  Function: boot_screen_anim
 **  Animated boot sequence
 *********************************************************************/
void boot_screen_anim() {
    boot_screen();
    int start = millis();
    int boot_img = 0;
    bool drawn = false;

    if (sdcardMounted) {
        if (SD.exists("/boot.jpg")) boot_img = 1;
        else if (SD.exists("/boot.gif")) boot_img = 3;
    }
    if (boot_img == 0 && LittleFS.exists("/boot.jpg")) boot_img = 2;
    else if (boot_img == 0 && LittleFS.exists("/boot.gif")) boot_img = 4;

    if (bruceConfig.theme.boot_img) boot_img = 5;

    tft.drawPixel(0, 0, 0); // sync display

    while (millis() < start + 7000) {
        if ((millis() - start > 2000) && !drawn) {
            tft.fillRect(0, 45, tftWidth, tftHeight - 45, bruceConfig.bgColor);
            if (boot_img > 0 && !drawn) {
                tft.fillScreen(bruceConfig.bgColor);

                switch (boot_img) {
                    case 5:
                        drawImg(
                            *bruceConfig.themeFS(),
                            bruceConfig.getThemeItemImg(bruceConfig.theme.paths.boot_img),
                            0,
                            0,
                            true,
                            3600
                        );
                        break;
                    case 1: drawImg(SD, "/boot.jpg", 0, 0, true); break;
                    case 2: drawImg(LittleFS, "/boot.jpg", 0, 0, true); break;
                    case 3: drawImg(SD, "/boot.gif", 0, 0, true, 3600); break;
                    case 4: drawImg(LittleFS, "/boot.gif", 0, 0, true, 3600); break;
                }
                tft.drawPixel(0, 0, 0);
            }
            drawn = true;
        }

#if !defined(LITE_VERSION)
        // Boot animation pattern
        if (!boot_img && (millis() - start > 2200) && (millis() - start) < 2700)
            tft.drawRect(2 * tftWidth / 3, tftHeight / 2, 2, 2, bruceConfig.priColor);
        if (!boot_img && (millis() - start > 2700) && (millis() - start) < 2900)
            tft.fillRect(0, 45, tftWidth, tftHeight - 45, bruceConfig.bgColor);
        if (!boot_img && (millis() - start > 2900) && (millis() - start) < 3400)
            tft.drawXBitmap(
                2 * tftWidth / 3 - 30,
                5 + tftHeight / 2,
                bruce_small_bits,
                bruce_small_width,
                bruce_small_height,
                bruceConfig.bgColor,
                bruceConfig.priColor
            );
        if (!boot_img && (millis() - start > 3400) && (millis() - start) < 3600)
            tft.fillScreen(bruceConfig.bgColor);
        if (!boot_img && (millis() - start > 3600))
            tft.drawXBitmap(
                (tftWidth - 238) / 2,
                (tftHeight - 133) / 2,
                bits,
                bits_width,
                bits_height,
                bruceConfig.bgColor,
                bruceConfig.priColor
            );
#endif

        if (check(AnyKeyPress)) {
            tft.fillScreen(bruceConfig.bgColor);
            delay(10);
            return;
        }
    }

    tft.fillScreen(bruceConfig.bgColor);
}

/*********************************************************************
 **  Function: init_clock
 *********************************************************************/
void init_clock() {
#if defined(HAS_RTC)
    _rtc.begin();
    _rtc.GetBm8563Time();
    _rtc.GetTime(&_time);
#endif
}

/*********************************************************************
 **  Function: init_led
 *********************************************************************/
void init_led() {
#ifdef HAS_RGB_LED
    beginLed();
#endif
}

/*********************************************************************
 **  Function: startup_sound
 *********************************************************************/
void startup_sound() {
    if (bruceConfig.soundEnabled == 0) return;

#if !defined(LITE_VERSION)
#if defined(BUZZ_PIN)
    _tone(5000, 50);
    delay(200);
    _tone(5000, 50);
#elif defined(HAS_NS4168_SPKR)
    if (bruceConfig.theme.boot_sound) {
        playAudioFile(bruceConfig.themeFS(), bruceConfig.getThemeItemImg(bruceConfig.theme.paths.boot_sound));
    } else if (SD.exists("/boot.wav")) {
        playAudioFile(&SD, "/boot.wav");
    } else if (LittleFS.exists("/boot.wav")) {
        playAudioFile(&LittleFS, "/boot.wav");
    }
#endif
#endif
}

/*********************************************************************
 **  Function: setup
 *********************************************************************/
void setup() {
    Serial.setRxBufferSize(SAFE_STACK_BUFFER_SIZE / 4);
    Serial.begin(115200);

    log_d("Total heap: %d", ESP.getHeapSize());
    log_d("Free heap: %d", ESP.getFreeHeap());

    if (psramInit()) log_d("PSRAM Started");
    if (psramFound()) log_d("PSRAM Found");
    else log_d("PSRAM Not Found");

    log_d("Total PSRAM: %d", ESP.getPsramSize());
    log_d("Free PSRAM: %d", ESP.getFreePsram());

    prog_handler = 0;
    sdcardMounted = wifiConnected = BLEConnected = false;

    bruceConfig.bright = 100;
    bruceConfig.rotation = ROTATION;

    _setup_gpio();

#if defined(HAS_SCREEN) && !defined(NO_TFT)
    tft.init();
    tft.setRotation(bruceConfig.rotation);
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_PURPLE, TFT_BLACK);
    tft.drawCentreString("Accensione", tft.width() / 2, tft.height() / 2, 3);
#else
    tft.begin();
#endif

    begin_storage();
    begin_tft();
    init_clock();
    init_led();
    _post_setup_gpio();

    xTaskCreate(taskInputHandler, "InputHandler", 4096, NULL, 2, &xHandle);

    bruceConfig.openThemeFile(bruceConfig.themeFS(), bruceConfig.themePath);

    if (!bruceConfig.instantBoot) {
        boot_screen_anim();
        startup_sound();
    }

    if (bruceConfig.wifiAtStartup) { xTaskCreate(wifiConnectTask, "wifiConnectTask", 4096, NULL, 2, NULL); }

    startSerialCommandsHandlerTask();
    wakeUpScreen();

    if (bruceConfig.startupApp != "" && !startupApp.startApp(bruceConfig.startupApp)) {
        bruceConfig.setStartupApp("");
    }
}

/*********************************************************************
 **  Function: loop
 *********************************************************************/
#if defined(HAS_SCREEN)
void loop() {
#if !defined(LITE_VERSION)
    if (interpreter_start) {
        TaskHandle_t interpreterTaskHandler = NULL;
        xTaskCreate(interpreterHandler, "interpreterHandler", 16384, NULL, 2, &interpreterTaskHandler);

        while (interpreter_start) { vTaskDelay(pdMS_TO_TICKS(500)); }
        interpreter_start = false;
        previousMillis = millis();
    }
#endif

    tft.fillScreen(bruceConfig.bgColor);
    mainMenu.begin();
    delay(1);
}

#else // Headless version

#include "core/wifi/webInterface.h"

void loop() {
    wifiConnecttoKnownNet();
    if (!wifiConnected) wifiDisconnect();

    Serial.println("Starting WebUI");
    startWebUi(!wifiConnected);

    Serial.println(
        "\n"
        "██████  ██████  ██    ██  ██████ ███████ \n"
        "██   ██ ██   ██ ██    ██ ██      ██      \n"
        "██████  ██████  ██    ██ ██      █████   \n"
        "██   ██ ██   ██ ██    ██ ██      ██      \n"
        "██████  ██   ██  ██████   ██████ ███████ \n"
        "                                         \n"
        "         PREDATORY FIRMWARE\n\n"
        "Tips: Connect to the WebUI for better experience\n"
        "      Add your network by sending: wifi add ssid password\n\n"
        "At your command:"
    );

    tft.fillScreen(bruceConfig.bgColor);
    mainMenu.begin();
    vTaskDelay(10 / portTICK_PERIOD_MS);
}
#endif
