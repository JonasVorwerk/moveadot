#include "M5Unified.h"
#include "M5GFX.h"

static int32_t w;
static int32_t h;
static int32_t btnAreaH;
static bool drawed = false;

void setup()
{
    auto cfg = M5.config();
    M5.begin(cfg);
    w = M5.Lcd.width();
    h = M5.Lcd.height();

    // Core2 / CoreS3 / CoreS3 SE have no physical A/B/C buttons — M5Unified
    // emulates them as touch zones along the bottom edge of the panel. With
    // height 0 the zone is unreachable on Core2 (raw touch Y maxes at 239,
    // below the threshold of 240), so reserve a few pixels.
    btnAreaH = 5;
    M5.setTouchButtonHeight(btnAreaH);

    M5.Lcd.fillScreen(WHITE);
    M5.Display.setTextColor(TFT_BLACK);
    M5.Display.setTextDatum(top_center);
    //M5.Display.drawString("Button Released", w / 2, 0, &fonts::FreeMonoBold12pt7b);
}

void loop()
{
    M5.update();
    bool a = M5.BtnA.isPressed();
    bool b = M5.BtnB.isPressed();
    bool c = M5.BtnC.isPressed();

    if (a || b || c)
    {
        M5.Display.fillRect(0, 0, w, h, WHITE);
        M5.Display.setTextDatum(top_center);
        M5.Display.drawString("Button  Detail:", w / 2, 0, &fonts::FreeMonoBold12pt7b);
        if (a) M5.Display.drawString("ButtonA Pressed", w / 2, 30, &fonts::FreeMonoBold12pt7b);
        if (b) M5.Display.drawString("ButtonB Pressed", w / 2, 60, &fonts::FreeMonoBold12pt7b);
        if (c) M5.Display.drawString("ButtonC Pressed", w / 2, 90, &fonts::FreeMonoBold12pt7b);
        drawed = true;
    }
    else if (drawed)
    {
        drawed = false;
        M5.Display.fillRect(0, 0, w, h, WHITE);
        M5.Display.drawString("Button Released", w / 2, 0, &fonts::FreeMonoBold12pt7b);
    }

    vTaskDelay(100);
}
