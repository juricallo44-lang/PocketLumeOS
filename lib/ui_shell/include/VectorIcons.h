// VectorIcons — line icons described by a tiny primitive program on a 48x48
// design grid, rendered once per size with lv_canvas, converted to an A8
// mask (PSRAM) and cached. Displayed with lv_img + an img_recolor style, so
// one cached mask serves every theme and colour.
#pragma once
#include <lvgl.h>
#include <stdint.h>

enum class IconId : uint8_t {
  Phone = 0, Messages, Weather, News, Clock, Calculator, Notes, Files, Calendar, Contacts, Mail, Browser,
  Maps, Tasks, Reminders, Journal, Shopping, Habits, Water, Breathe, Wallet, Books, Compass, Bookmarks,
  Convert, TipSplit, Percent, Password, Morse, Binary, Colors, Flashlight, Dice, Coin, Random, Multiply,
  MetroRun, Reaction, Game2048, Music, Photos, Camera, Settings, About,
  // shell / misc
  Lock, Mic, Star, Pin, Search, Person, Speaker, Wifi, Sun, Moon,
  // weather
  WxClearDay, WxClearNight, WxPartlyDay, WxPartlyNight, WxCloudy, WxFog, WxDrizzle, WxRain, WxSnow, WxShowers,
  WxThunder,
  // music player
  Shuffle, Repeat, RepeatOne, Heart, HeartFilled, More, Queue, Sliders, Disc, Playlist, Radio, Lyrics, Visualizer,
  Timer, Folder, Back, Grid, List, Sort, Plus, Info, Tag, Prev, Next, Play, Pause,
  Count
};

namespace VectorIcons {
void begin();                                        // UI task, after LVGL init
const lv_img_dsc_t *get(IconId id, int size);        // cached A8 mask
lv_obj_t *create(lv_obj_t *parent, IconId id, int size, lv_style_t *colorStyle);
void setIcon(lv_obj_t *img, IconId id, int size);
IconId weather(uint8_t wmoGroup, bool day);         // oslogic::WeatherGroup -> icon
} // namespace VectorIcons
