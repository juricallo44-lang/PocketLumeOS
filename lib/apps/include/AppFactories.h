// AppFactories - one factory per app. Each app's factory is listed here as
// soon as the app exists; OS_REQUIRE_ALL_FACTORIES turns a missing one into a
// compile error (set once all 44 apps are in, end of Phase 4).
#pragma once
#include "AppBase.h"

#ifndef OS_REQUIRE_ALL_FACTORIES
#define OS_REQUIRE_ALL_FACTORIES 1
#endif

#define OS_FACTORY(ID) OS_FACTORY_##ID

AppBase *createCalculatorApp();
AppBase *createConvertApp();
AppBase *createTipSplitApp();
AppBase *createPercentApp();
AppBase *createPasswordApp();
AppBase *createMorseApp();
AppBase *createBinaryApp();
AppBase *createColorsApp();
AppBase *createDiceApp();
AppBase *createFlashlightApp();
AppBase *createReactionApp();
AppBase *createGame2048App();
AppBase *createBreatheApp();
AppBase *createCoinApp();
AppBase *createRandomApp();
AppBase *createMultiplyApp();
AppBase *createAboutApp();
AppBase *createSettingsApp();
AppBase *createMetroRunApp();
AppBase *createCompassApp();
AppBase *createMapsApp();
AppBase *createCameraApp();
AppBase *createMusicApp();
AppBase *createPhotosApp();
AppBase *createBooksApp();
AppBase *createFilesApp();
AppBase *createMailApp();
AppBase *createMessagesApp();
AppBase *createPhoneApp();
AppBase *createBrowserApp();
AppBase *createNewsApp();
AppBase *createWeatherApp();
AppBase *createBookmarksApp();
AppBase *createContactsApp();
AppBase *createCalendarApp();
AppBase *createClockApp();
AppBase *createNotesApp();
AppBase *createTasksApp();
AppBase *createShoppingApp();
AppBase *createJournalApp();
AppBase *createRemindersApp();
AppBase *createHabitsApp();
AppBase *createWaterApp();
AppBase *createWalletApp();
AppBase *createAiAssistantApp();
AppBase *createAppStoreApp();
AppBase *createGamesApp();
AppBase *createDrumsApp();
AppBase *createBtRemoteApp();

#define OS_FACTORY_Phone (&createPhoneApp)
#define OS_FACTORY_Messages (&createMessagesApp)
#define OS_FACTORY_Weather (&createWeatherApp)
#define OS_FACTORY_News (&createNewsApp)
#define OS_FACTORY_Clock (&createClockApp)
#define OS_FACTORY_Calculator (&createCalculatorApp)
#define OS_FACTORY_Notes (&createNotesApp)
#define OS_FACTORY_Files (&createFilesApp)
#define OS_FACTORY_Calendar (&createCalendarApp)
#define OS_FACTORY_Contacts (&createContactsApp)
#define OS_FACTORY_Mail (&createMailApp)
#define OS_FACTORY_Browser (&createBrowserApp)
#define OS_FACTORY_Maps (&createMapsApp)
#define OS_FACTORY_Tasks (&createTasksApp)
#define OS_FACTORY_Reminders (&createRemindersApp)
#define OS_FACTORY_Journal (&createJournalApp)
#define OS_FACTORY_Shopping (&createShoppingApp)
#define OS_FACTORY_Habits (&createHabitsApp)
#define OS_FACTORY_Water (&createWaterApp)
#define OS_FACTORY_Breathe (&createBreatheApp)
#define OS_FACTORY_Wallet (&createWalletApp)
#define OS_FACTORY_Books (&createBooksApp)
#define OS_FACTORY_Compass (&createCompassApp)
#define OS_FACTORY_Bookmarks (&createBookmarksApp)
#define OS_FACTORY_Convert (&createConvertApp)
#define OS_FACTORY_TipSplit (&createTipSplitApp)
#define OS_FACTORY_Percent (&createPercentApp)
#define OS_FACTORY_Password (&createPasswordApp)
#define OS_FACTORY_Morse (&createMorseApp)
#define OS_FACTORY_Binary (&createBinaryApp)
#define OS_FACTORY_Colors (&createColorsApp)
#define OS_FACTORY_Flashlight (&createFlashlightApp)
#define OS_FACTORY_Dice (&createDiceApp)
#define OS_FACTORY_Coin (&createCoinApp)
#define OS_FACTORY_Random (&createRandomApp)
#define OS_FACTORY_Multiply (&createMultiplyApp)
#define OS_FACTORY_MetroRun (&createMetroRunApp)
#define OS_FACTORY_Reaction (&createReactionApp)
#define OS_FACTORY_Game2048 (&createGame2048App)
#define OS_FACTORY_Music (&createMusicApp)
#define OS_FACTORY_Photos (&createPhotosApp)
#define OS_FACTORY_Camera (&createCameraApp)
#define OS_FACTORY_Settings (&createSettingsApp)
#define OS_FACTORY_About (&createAboutApp)
#define OS_FACTORY_AiAssistant (&createAiAssistantApp)
#define OS_FACTORY_AppStore (&createAppStoreApp)
#define OS_FACTORY_Games (&createGamesApp)
#define OS_FACTORY_Drums (&createDrumsApp)
#define OS_FACTORY_BtRemote (&createBtRemoteApp)
