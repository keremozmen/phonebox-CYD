#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <lvgl.h>
#include "board.h"
#include "phonebox.h"

namespace {
TFT_eSPI tft;
SPIClass touchSPI(VSPI);
XPT2046_Touchscreen touch(TOUCH_CS);
lv_disp_draw_buf_t drawBuffer;
lv_color_t pixels[SCREEN_W * 16];
lv_obj_t *statusLabel, *metric[3], *bar[3], *temps, *title, *artist, *volumeLabel, *playLabel;
lv_obj_t *shortcutPage, *shortcutButtons[6], *shortcutLabels[6], *pageLabel;
lv_obj_t *mediaButtons[6];
char shortcutIds[6][80]{};
size_t shortcutOffset = 0, shortcutCount = 0;
uint32_t seenRevision = 0;
const uint32_t BG = 0x111827, CARD = 0x243247, ACCENT = 0xf97316, FG = 0xf1f5f9, MUTED = 0x94a3b8;
lv_color_t col(uint32_t hex) { return lv_color_hex(hex); }
void flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *data) {
    uint32_t w = area->x2 - area->x1 + 1, h = area->y2 - area->y1 + 1;
    tft.startWrite(); tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.pushColors((uint16_t*)data, w*h, true); tft.endWrite();
    lv_disp_flush_ready(drv);
}
void readTouch(lv_indev_drv_t *, lv_indev_data_t *data) {
    if (!touch.touched()) { data->state = LV_INDEV_STATE_REL; return; }
    TS_Point p = touch.getPoint();
    int x = constrain(map(p.x, TOUCH_X_MIN, TOUCH_X_MAX, 0, SCREEN_W-1), 0, SCREEN_W-1);
    int y = constrain(map(p.y, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, SCREEN_H-1), 0, SCREEN_H-1);
    data->point.x = TOUCH_INVERT_X ? SCREEN_W-1-x : x;
    data->point.y = TOUCH_INVERT_Y ? SCREEN_H-1-y : y;
    data->state = LV_INDEV_STATE_PR;
}
lv_obj_t *label(lv_obj_t *parent, const char *text, int x, int y, int w, bool big = false) {
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_pos(o, x, y); lv_obj_set_width(o, w);
    lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
    lv_label_set_text(o, text);
    lv_obj_set_style_text_color(o, col(FG), 0);
    if (big) lv_obj_set_style_text_font(o, &lv_font_montserrat_20, 0);
    return o;
}
lv_obj_t *button(lv_obj_t *parent, const char *text, int x, int y, int w, int h, lv_event_cb_t cb, void *arg = nullptr) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_pos(b,x,y); lv_obj_set_size(b,w,h);
    lv_obj_set_style_bg_color(b,col(CARD),0);
    lv_obj_set_style_bg_color(b,col(ACCENT),LV_STATE_PRESSED);
    lv_obj_set_style_radius(b,7,0);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l,w-8); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l,text); lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED,arg);
    return b;
}
void command(lv_event_t *e) { phoneBoxCommand((const char*)lv_event_get_user_data(e)); }
void shortcut(lv_event_t *e) {
    size_t i = (size_t)lv_event_get_user_data(e);
    if (i < 6 && shortcutIds[i][0]) phoneBoxCommand(shortcutPath(shortcutIds[i]).c_str());
}
void renderShortcuts(const Snapshot &s) {
    shortcutCount = s.count;
    if (shortcutOffset >= shortcutCount) shortcutOffset = 0;
    for (size_t i = 0; i < 6; ++i) {
        size_t n = shortcutOffset+i;
        if (n < s.count) {
            strcpy(shortcutIds[i],s.shortcuts[n].id);
            lv_label_set_text(shortcutLabels[i],s.shortcuts[n].label);
            lv_obj_clear_flag(shortcutButtons[i],LV_OBJ_FLAG_HIDDEN);
            if (s.online) lv_obj_clear_state(shortcutButtons[i],LV_STATE_DISABLED);
            else lv_obj_add_state(shortcutButtons[i],LV_STATE_DISABLED);
        } else { shortcutIds[i][0]=0; lv_obj_add_flag(shortcutButtons[i],LV_OBJ_FLAG_HIDDEN); }
    }
    lv_label_set_text_fmt(pageLabel,"%u / %u",(unsigned)(shortcutOffset/6+1),(unsigned)max((size_t)1,(shortcutCount+5)/6));
}
void paginate(lv_event_t *e) {
    if (lv_event_get_user_data(e)) { if (shortcutOffset+6 < shortcutCount) shortcutOffset+=6; }
    else if (shortcutOffset>=6) shortcutOffset-=6;
    renderShortcuts(phoneBoxSnapshot());
}
void ui() {
    lv_obj_t *screen=lv_scr_act();
    lv_obj_set_style_bg_color(screen,col(BG),0);
    label(screen,"PHONEBOX  /  CYD",8,4,188,true);
    statusLabel=label(screen,"Starting...",8,28,304);
    lv_obj_set_style_text_color(statusLabel,col(MUTED),0);
    lv_obj_t *tabs=lv_tabview_create(screen,LV_DIR_TOP,32);
    lv_obj_set_pos(tabs,0,49); lv_obj_set_size(tabs,320,191);
    lv_obj_set_style_bg_color(tabs,col(BG),0);
    lv_obj_t *tabbar=lv_tabview_get_tab_btns(tabs);
    lv_obj_set_style_bg_color(tabbar,col(CARD),0); lv_obj_set_style_text_color(tabbar,col(FG),0);
    lv_obj_set_style_bg_color(tabbar,col(ACCENT),LV_PART_ITEMS|LV_STATE_CHECKED);
    lv_obj_t *home=lv_tabview_add_tab(tabs,"System");
    lv_obj_t *media=lv_tabview_add_tab(tabs,"Media");
    shortcutPage=lv_tabview_add_tab(tabs,"Keys");
    for (lv_obj_t *p : {home,media,shortcutPage}) {
        lv_obj_set_style_pad_all(p,0,0); lv_obj_clear_flag(p,LV_OBJ_FLAG_SCROLLABLE);
    }
    const char *names[]={"CPU","GPU","RAM"};
    for(int i=0;i<3;++i) {
        int y=8+i*40;
        label(home,names[i],10,y,55,true);
        bar[i]=lv_bar_create(home); lv_obj_set_pos(bar[i],69,y+5); lv_obj_set_size(bar[i],182,15);
        lv_bar_set_range(bar[i],0,100); lv_obj_set_style_bg_color(bar[i],col(CARD),0);
        lv_obj_set_style_bg_color(bar[i],col(ACCENT),LV_PART_INDICATOR);
        metric[i]=label(home,"--",259,y,58,true);
    }
    temps=label(home,"CPU -- C    GPU -- C",10,130,300);
    title=label(media,"No track",10,6,300,true);
    artist=label(media,"",10,32,300);
    mediaButtons[0]=button(media,"Prev",9,54,96,40,command,(void*)"/api/media/prev");
    mediaButtons[1]=button(media,"Play/Pause",112,54,96,40,command,(void*)"/api/media/playpause");
    playLabel=lv_obj_get_child(mediaButtons[1],0);
    mediaButtons[2]=button(media,"Next",215,54,96,40,command,(void*)"/api/media/next");
    volumeLabel=label(media,"Volume --",10,101,300);
    mediaButtons[3]=button(media,"Vol -",9,119,96,34,command,(void*)"/api/volume?op=down");
    mediaButtons[4]=button(media,"Mute",112,119,96,34,command,(void*)"/api/volume?op=mute");
    mediaButtons[5]=button(media,"Vol +",215,119,96,34,command,(void*)"/api/volume?op=up");
    for (size_t i=0;i<6;++i) {
        shortcutButtons[i]=button(shortcutPage,"",8+(i%3)*104,7+(i/3)*54,96,48,shortcut,(void*)i);
        shortcutLabels[i]=lv_obj_get_child(shortcutButtons[i],0);
        lv_obj_add_flag(shortcutButtons[i],LV_OBJ_FLAG_HIDDEN);
    }
    button(shortcutPage,"<",8,119,62,34,paginate,nullptr);
    button(shortcutPage,">",250,119,62,34,paginate,(void*)1);
    pageLabel=label(shortcutPage,"1 / 1",118,128,90);
}
void render(const Snapshot &s) {
    if (s.online) lv_label_set_text_fmt(statusLabel,"%s | Connected",s.host);
    else lv_label_set_text(statusLabel,s.status);
    lv_obj_set_style_text_color(statusLabel,col(s.online?0x86efac:MUTED),0);
    int values[]={s.cpu,s.gpu,s.ram};
    for(int i=0;i<3;++i) {
        int v=s.online?values[i]:-1;
        lv_bar_set_value(bar[i],v<0?0:v,LV_ANIM_OFF);
        if (v<0) lv_label_set_text(metric[i],"--");
        else lv_label_set_text_fmt(metric[i],"%d%%",v);
    }
    char c[12],g[12];
    if(s.online&&s.cpuTemp>=0) snprintf(c,sizeof(c),"%d",s.cpuTemp); else strcpy(c,"--");
    if(s.online&&s.gpuTemp>=0) snprintf(g,sizeof(g),"%d",s.gpuTemp); else strcpy(g,"--");
    lv_label_set_text_fmt(temps,"CPU %s C    GPU %s C",c,g);
    lv_label_set_text(title,s.online&&s.track[0]?s.track:"No track");
    lv_label_set_text(artist,s.online?s.artist:"");
    lv_label_set_text(playLabel,s.online&&s.playing?"Pause":"Play");
    if(s.online&&s.volume>=0) lv_label_set_text_fmt(volumeLabel,"Volume %d%% %s",s.volume,s.muted?"(muted)":"");
    else lv_label_set_text(volumeLabel,"Volume --");
    for (size_t i=0;i<6;++i) {
        if(s.online && (i<3 || s.volume>=0)) lv_obj_clear_state(mediaButtons[i],LV_STATE_DISABLED);
        else lv_obj_add_state(mediaButtons[i],LV_STATE_DISABLED);
    }
    renderShortcuts(s);
}
}
void setup() {
    Serial.begin(115200);
    tft.init(); tft.setRotation(1); pinMode(21,OUTPUT); digitalWrite(21,HIGH);
    touchSPI.begin(TOUCH_CLK,TOUCH_MISO,TOUCH_MOSI,TOUCH_CS);
    touch.begin(touchSPI); touch.setRotation(1);
    lv_init(); lv_disp_draw_buf_init(&drawBuffer,pixels,nullptr,SCREEN_W*16);
    static lv_disp_drv_t display; lv_disp_drv_init(&display);
    display.hor_res=SCREEN_W; display.ver_res=SCREEN_H; display.flush_cb=flush; display.draw_buf=&drawBuffer;
    lv_disp_drv_register(&display);
    static lv_indev_drv_t input; lv_indev_drv_init(&input); input.type=LV_INDEV_TYPE_POINTER; input.read_cb=readTouch; lv_indev_drv_register(&input);
    ui(); startPhoneBox(); render(phoneBoxSnapshot());
}
void loop() {
    static uint32_t last=millis();
    uint32_t now=millis(); lv_tick_inc(now-last); last=now;
    Snapshot s=phoneBoxSnapshot();
    if(s.revision!=seenRevision) { seenRevision=s.revision; render(s); }
    lv_timer_handler(); delay(10);
}
