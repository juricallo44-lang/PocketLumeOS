#include "AppRegistry.h"

#include "AppFactories.h"

namespace {
#define OS_APP(ID, NAME, DESC) {AppId::ID, NAME, IconId::ID, DESC, OS_FACTORY(ID)}

constexpr AppInfo kApps[] = {
    // Page 1 - communication & core
    OS_APP(Phone, "Phone", "Dialpad, call log, speed dial and real device-to-device intercom calls"),
    OS_APP(Messages, "Messages", "Chat with nearby PocketlumeOS devices over ESP-NOW or your LAN"),
    OS_APP(Weather, "Weather", "Current conditions, 24 h chart and 7-day forecast from Open-Meteo"),
    OS_APP(News, "News", "Hacker News stories, comments and a readable article view"),
    OS_APP(Clock, "Clock", "World clocks, alarms, stopwatch with laps and a countdown timer"),
    OS_APP(Calculator, "Calculator", "Standard and scientific calculator with history"),
    OS_APP(Notes, "Notes", "Plain-text notes with search, saved on the device"),
    OS_APP(Files, "Files", "Browse, copy, move and rename files on flash and the SD card"),
    OS_APP(Calendar, "Calendar", "Month view with events and agenda"),
    OS_APP(Contacts, "Contacts", "People with phone, email and linked PocketlumeOS devices"),
    OS_APP(Mail, "Mail", "LAN Mail - device to device, not internet email"),
    OS_APP(Browser, "Browser", "Text-mode web browser with history and bookmarks"),
    // Page 2 - productivity & life
    OS_APP(Maps, "Maps", "Offline world map with cities, search and distance measuring"),
    OS_APP(Tasks, "Tasks", "To-do list with priorities and due dates"),
    OS_APP(Reminders, "Reminders", "Timed reminders that fire even when the app is closed"),
    OS_APP(Journal, "Journal", "One entry per day with a mood rating"),
    OS_APP(Shopping, "Shopping", "Shopping list grouped by aisle"),
    OS_APP(Habits, "Habits", "Track up to 8 daily habits and their streaks"),
    OS_APP(Water, "Water", "Daily water goal, quick-add and a 7-day history"),
    OS_APP(Breathe, "Breathe", "Guided breathing: 4-7-8, box and custom patterns"),
    OS_APP(Wallet, "Wallet", "Income and expenses by category with monthly totals"),
    OS_APP(Books, "Books", "E-book reader for .txt files with bookmarks"),
    OS_APP(Compass, "Compass", "Compass dial with sunrise, sunset and sun direction"),
    OS_APP(Bookmarks, "Bookmarks", "Saved web pages in folders"),
    // Page 3 - tools
    OS_APP(Convert, "Convert", "Unit converter: length, mass, temperature, volume, speed, data"),
    OS_APP(TipSplit, "Tip Split", "Split a bill with tip between friends"),
    OS_APP(Percent, "Percent", "Percentages, ratios and percent change"),
    OS_APP(Password, "Password", "Strong password and passphrase generator"),
    OS_APP(Morse, "Morse", "Translate text to Morse code and play it"),
    OS_APP(Binary, "Binary", "32-bit number in decimal, hex, binary and octal"),
    OS_APP(Colors, "Colors", "Color picker with HEX, RGB565 and HSV values"),
    OS_APP(Flashlight, "Flashlight", "Screen light in white, warm and red, plus SOS"),
    OS_APP(Dice, "Dice", "Roll D4 to D100 with modifiers"),
    OS_APP(Coin, "Coin", "Flip a coin and keep stats"),
    OS_APP(Random, "Random", "Random numbers, yes/no and list picker"),
    OS_APP(Multiply, "Multiply", "60-second times-table speed drill"),
    // Page 4 - games & media
    OS_APP(MetroRun, "Metro Run", "Three-lane endless runner"),
    OS_APP(Reaction, "Reaction", "Five-round reflex test"),
    OS_APP(Game2048, "2048", "Slide and merge tiles to reach 2048"),
    OS_APP(Music, "Music", "Music player, chiptune studio and voice recorder"),
    OS_APP(Photos, "Photos", "Gallery for BMP, PNG and JPG pictures"),
    OS_APP(Camera, "Camera", "QR code maker for Wi-Fi, contacts, text and links"),
    OS_APP(Settings, "Settings", "Wi-Fi, display, sound, time, security and storage"),
    OS_APP(About, "About", "Device info, hardware checks and the user guide"),
    OS_APP(AiAssistant, "AI Assistant", "Cloud AI chatbot powered by your Google Gemini or NVIDIA API key"),
    OS_APP(AppStore, "App Store", "Install mini-apps from GitHub and update PocketlumeOS over Wi-Fi"),
    OS_APP(Games, "Games", "17 classic board and puzzle games including Chess, Ludo, Checkers and Othello"),
    OS_APP(Drums, "Drums", "16-step drum machine & pocket synth with live pads and beat presets"),
    OS_APP(BtRemote, "BT Remote", "Wireless Bluetooth HID media remote, presentation clicker and keyboard"),
};
#undef OS_APP

constexpr int kCount = (int)(sizeof(kApps) / sizeof(kApps[0]));
static_assert(kCount == 49, "the launcher table must list exactly 49 apps");
static_assert(kCount == kAppCount, "AppId and the registry table must agree");

constexpr bool idsInOrder() {
  for (int i = 0; i < kCount; ++i)
    if ((int)kApps[i].id != i) return false;
  return true;
}
static_assert(idsInOrder(), "registry entries must follow the AppId order");

constexpr bool allHaveFactories() {
  for (int i = 0; i < kCount; ++i)
    if (kApps[i].factory == nullptr) return false;
  return true;
}
static_assert(!OS_REQUIRE_ALL_FACTORIES || allHaveFactories(), "every app needs a factory");
} // namespace

namespace AppRegistry {
const AppInfo *table() { return kApps; }
int count() { return kCount; }
} // namespace AppRegistry
