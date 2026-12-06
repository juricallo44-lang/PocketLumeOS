// Music indexer rules (os_logic/musicscan.h): which folders and files the scan takes.
#include <unity.h>

#include "os_logic/musicscan.h"

using namespace oslogic;

static void test_scan_skip_rules() {
  TEST_ASSERT_TRUE(skipScanDir(".thumbs"));
  TEST_ASSERT_TRUE(skipScanDir("System Volume Information"));
  TEST_ASSERT_TRUE(skipScanDir("$RECYCLE.BIN"));
  TEST_ASSERT_TRUE(skipScanDir(".Trashes"));
  TEST_ASSERT_TRUE(skipScanDir(".Spotlight-V100"));
  TEST_ASSERT_TRUE(skipScanDir("LOST.DIR"));
  TEST_ASSERT_TRUE(skipScanDir(".git"));
  TEST_ASSERT_FALSE(skipScanDir("Music.old"));
  TEST_ASSERT_FALSE(skipScanDir("My Music"));
  TEST_ASSERT_FALSE(skipScanDir("music"));
}

static void test_scan_ext() {
  TEST_ASSERT_EQUAL(MusicExt::Mp3, musicExt("A.MP3"));
  TEST_ASSERT_EQUAL(MusicExt::M4a, musicExt("b.M4A"));
  TEST_ASSERT_EQUAL(MusicExt::Aac, musicExt("c.aac"));
  TEST_ASSERT_EQUAL(MusicExt::Wav, musicExt("song.wav"));
  TEST_ASSERT_EQUAL(MusicExt::None, musicExt("._c.mp3"));
  TEST_ASSERT_EQUAL(MusicExt::None, musicExt("d.flac"));
  TEST_ASSERT_EQUAL(MusicExt::None, musicExt("mp3"));
  TEST_ASSERT_EQUAL(MusicExt::None, musicExt(""));
}

static void test_scan_folder_art() {
  TEST_ASSERT_EQUAL(1, folderArtRank("Cover.JPG"));
  TEST_ASSERT_EQUAL(2, folderArtRank("folder.png"));
  TEST_ASSERT_EQUAL(3, folderArtRank("front.jpeg"));
  TEST_ASSERT_EQUAL(4, folderArtRank("Album.jpg"));
  TEST_ASSERT_EQUAL(0, folderArtRank("back.jpg"));
  TEST_ASSERT_EQUAL(0, folderArtRank("cover.gif"));
  TEST_ASSERT_EQUAL(0, folderArtRank("covers.jpg"));
}

void runMusicScanTests() {
  RUN_TEST(test_scan_skip_rules);
  RUN_TEST(test_scan_ext);
  RUN_TEST(test_scan_folder_art);
}
