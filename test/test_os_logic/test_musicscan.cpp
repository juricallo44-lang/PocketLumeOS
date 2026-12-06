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

static void test_scan_ids_moved() {
  const int32_t same[3] = {0, 1, 2};
  TEST_ASSERT_FALSE(idsMoved(same, 3, 3));
  TEST_ASSERT_FALSE(idsMoved(same, 0, 0));
  TEST_ASSERT_TRUE(idsMoved(same, 3, 4));   // a song added at the end
  TEST_ASSERT_TRUE(idsMoved(same, 3, 2));   // the list got shorter
  TEST_ASSERT_TRUE(idsMoved(same, 0, 5));   // first scan
  const int32_t gone[3] = {0, -1, 1};
  TEST_ASSERT_TRUE(idsMoved(gone, 3, 2));
  const int32_t swapped[2] = {1, 0};
  TEST_ASSERT_TRUE(idsMoved(swapped, 2, 2));
}

static void test_scan_remap_ids() {
  const int32_t map[4] = {2, -1, 0, 1}; // old id -> new id
  int32_t ids[4] = {3, -1, 0, 2};       // -1: not a track id (left alone)
  TEST_ASSERT_EQUAL(4, remapIds(ids, 4, map, 4));
  TEST_ASSERT_EQUAL(1, ids[0]);
  TEST_ASSERT_EQUAL(-1, ids[1]);
  TEST_ASSERT_EQUAL(2, ids[2]);
  TEST_ASSERT_EQUAL(0, ids[3]);
  int32_t lost[4] = {0, 1, 2, 3}; // id 1 is gone: entries from there on are dropped
  TEST_ASSERT_EQUAL(1, remapIds(lost, 4, map, 4));
  TEST_ASSERT_EQUAL(2, lost[0]);
  int32_t out[2] = {0, 7}; // 7 is past the old table
  TEST_ASSERT_EQUAL(1, remapIds(out, 2, map, 4));
  int32_t any[1] = {0};
  TEST_ASSERT_EQUAL(0, remapIds(any, 1, nullptr, 0)); // no map: every id is lost
}

void runMusicScanTests() {
  RUN_TEST(test_scan_skip_rules);
  RUN_TEST(test_scan_ext);
  RUN_TEST(test_scan_folder_art);
  RUN_TEST(test_scan_ids_moved);
  RUN_TEST(test_scan_remap_ids);
}
