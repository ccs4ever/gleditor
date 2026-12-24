/**
 * @file module_signature_test.cpp
 * @brief The text of a call's signature (design/vortex-module-abi-extensions.md
 *        §9.3): what it reads as, and when an import's and an export's agree.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/module_signature.hpp"

namespace zigzag::vortex::abi {
namespace {

using testing::HasSubstr;

std::string readBack(const std::string_view text) {
  const auto signature = parseSignature(text);
  return signature ? signatureText(*signature) : "error: " + signature.error();
}

TEST(ModuleSignatureTest, ASignatureReadsBackAsItself) {
  for (const auto *text :
       {"Int Int -> Int", "Int", "[Int] -> [[Int]]", "Int* -> Int*",
        "(Int, Str) _ -> Tree?", "Float Bool -> (Int, [Str])",
        "(Int -> Int) [Int] -> [Int]", "(Int Str -> [Int]*) -> Bool",
        "(-> Int) Int -> Int", "[(-> [Int]*)] -> (-> Int)"})
    EXPECT_EQ(readBack(text), text);
  // An export of no arguments may be written with its arrow, and one type in
  // parentheses is that type.
  EXPECT_EQ(readBack("-> Int"), "Int");
  EXPECT_EQ(readBack("(Int) -> Int"), "Int -> Int");
  EXPECT_EQ(readBack("( ->Int ) -> Int"), "(-> Int) -> Int");
}

TEST(ModuleSignatureTest, WhatIsNoSignatureSaysWhy) {
  for (const auto *text :
       {"", "Int Int", "Int ->", "-> Int Int", "[Int -> Int", "Int? -> Int",
        "-> Int*?", "Int -> $x", "(Int Str) -> Int", "(Int -> Int", "() -> Int",
        "(->) -> Int"})
    EXPECT_THAT(readBack(text), HasSubstr("error: ")) << text;
}

std::optional<std::string> conflict(const std::string_view wanted,
                                    const std::string_view offered) {
  return signatureConflict(*parseSignature(offered), *parseSignature(wanted));
}

TEST(ModuleSignatureTest, AnImportMayOnlyNarrowWhatTheExportSays) {
  EXPECT_FALSE(conflict("Int -> Int", "Int -> Int"));
  EXPECT_FALSE(conflict("Int -> Int", "_ -> _"));
  EXPECT_FALSE(conflict("Int -> Int", "Int -> Int*"));
  EXPECT_FALSE(conflict("[Int] -> Int", "[_] -> Int"));
  EXPECT_THAT(conflict("Str -> Int", "Int -> Int").value_or(""),
              HasSubstr("argument 1 is Int, not Str"));
  EXPECT_THAT(conflict("Int -> Str", "Int -> Int").value_or(""),
              HasSubstr("Int, not Str"));
  EXPECT_TRUE(conflict("Int -> Int", "Int Int -> Int"));
  EXPECT_TRUE(conflict("[Str] -> Int", "[Int] -> Int"));
}

} // namespace
} // namespace zigzag::vortex::abi
