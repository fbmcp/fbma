// Author: Ioannis Brant-Ioannidis

// The cursor: values, tokens, and the tracker.

#include "src/engine/cursor.h"

#include <string>

#include "gtest/gtest.h"

namespace fbma::internal {
namespace {

CursorValue Num(const char* t) { return ClassifyCursor(true, t, 0); }
CursorValue Txt(const char* t) { return ClassifyCursor(false, t, 0); }

TEST(CursorTest, Kinds) {
  EXPECT_EQ(Num("42").kind, 'i');
  EXPECT_EQ(Num("-7").kind, 'i');
  EXPECT_EQ(Num("4.5").kind, 'r');
  EXPECT_EQ(Num("1e3").kind, 'r');
  EXPECT_EQ(Num("99999999999999999999").kind, 'r');
  EXPECT_EQ(Txt("2026-11-29T10:00:00Z").kind, 'd');
  EXPECT_EQ(Txt("2026-11-29").kind, 'd');
  EXPECT_EQ(Txt("abc").kind, 't');
  EXPECT_EQ(Txt("12345").kind, 't');  // Digits in text stay text.
  EXPECT_EQ(Txt("-12").kind, 't');
}

TEST(CursorTest, Compare) {
  EXPECT_LT(CompareCursor(Num("9"), Num("10")), 0);
  EXPECT_LT(CompareCursor(Num("9.5"), Num("10")), 0);
  EXPECT_GT(CompareCursor(Num("10.5"), Num("10")), 0);
  EXPECT_EQ(CompareCursor(Txt("2026-11-29T10:00:00+02:00"),
                          Txt("2026-11-29T08:00:00Z")),
            0);
  EXPECT_LT(CompareCursor(Txt("2026-11-29T10:00:00+02:00"),
                          Txt("2026-11-29T09:00:00Z")),
            0);
  EXPECT_LT(CompareCursor(Txt("a"), Txt("b")), 0);
  EXPECT_LT(CompareCursor(Txt("B"), Txt("a")), 0);  // Bytes.
}

TEST(CursorTest, TokensRoundTrip) {
  CursorToken t;
  t.value = Txt("a \"quoted\"\\ \x01 value");
  t.ids = {"z", "a", "with,comma", "q\"uote"};
  const std::string enc = EncodeCursor(t);
  EXPECT_EQ(enc.substr(0, 3), "t:[");
  CursorToken back;
  ASSERT_TRUE(DecodeCursor(enc, 0, &back));
  EXPECT_EQ(back.value.text, t.value.text);
  EXPECT_EQ(back.ids, t.ids);
  EXPECT_EQ(EncodeCursor(back), enc);

  CursorToken n;
  n.value = Num("12");
  n.ids = {"1"};
  EXPECT_EQ(EncodeCursor(n), R"(i:["12","1"])");
  EXPECT_TRUE(DecodeCursor(R"(r:["1.5"])", 0, &back));
  EXPECT_TRUE(back.ids.empty());
  EXPECT_FALSE(DecodeCursor(R"(r:["15"])", 0, &back));
  EXPECT_FALSE(DecodeCursor(R"(t:["a"]x)", 0, &back));
  EXPECT_FALSE(DecodeCursor(R"(t:["a" ,"b"])", 0, &back));
  EXPECT_FALSE(DecodeCursor(R"(t:["\n"])", 0, &back));
}

TEST(CursorTest, Tracker) {
  CursorToken after;
  after.value = Num("10");
  after.ids = {"a"};
  CursorTracker t(&after);
  EXPECT_TRUE(t.Old(Num("9"), "x"));
  EXPECT_TRUE(t.Old(Num("10"), "a"));
  EXPECT_FALSE(t.Old(Num("10"), "b"));
  EXPECT_FALSE(t.Old(Num("11"), "a"));
  bool too_many = false;
  t.See(Num("10"), "b");
  EXPECT_EQ(*t.Next(10, &too_many), R"(i:["10","a","b"])");
  t.See(Num("12"), "c");
  t.See(Num("11"), "d");
  t.See(Num("12"), "e");
  EXPECT_EQ(*t.Next(10, &too_many), R"(i:["12","c","e"])");
  EXPECT_FALSE(t.Next(1, &too_many).has_value());
  EXPECT_TRUE(too_many);

  CursorTracker fresh(nullptr);
  EXPECT_FALSE(fresh.Next(10, &too_many).has_value());
  EXPECT_FALSE(too_many);
}

}  // namespace
}  // namespace fbma::internal
