/**
 * @file found.cpp
 * @brief The faults that the language fuzzers and their readers found, and
 *        what each design has that its language does not.
 *
 * Each has the smallest program that shows it. `language-fuzz LANGUAGE --found`
 * runs them and says what each does now.
 */
#include "found.hpp"

#include <array>

namespace xanadu::fuzz {
namespace {

constexpr auto kFails    = Ran::How::Failed;
constexpr auto kRejected = Ran::How::Rejected;

Ran gives(std::string text) {
  return {.how = Ran::How::Answered, .text = std::move(text)};
}
Ran fails(std::string why = {}) {
  return {.how = kFails, .text = std::move(why)};
}
Ran rejected(std::string why = {}) {
  return {.how = kRejected, .text = std::move(why)};
}

} // namespace

// -- Vicon
// ------------------------------------------------------------------------

std::span<const FoundFault> viconFound() {
  static const std::array kFound{
      FoundFault{"a statement that fails ends the program",
                 "A failing statement stops every one after it, in silence; "
                 "each is to be bounded (design section 4.4).",
                 "0 < 0\n5\n", gives("5"), false},
      FoundFault{"an earlier statement runs the later ones again",
                 "A statement that has two results leaves its choice open, so "
                 "what follows it runs twice.",
                 "0 | 1\nwrite(5)\n", gives("5"), false},
      FoundFault{"what a while sets is lost after it",
                 "`:=` is undone when the loop ends, though section 4.3 has it "
                 "stay; only `<-` is to be undone.",
                 "i := 0\nwhile i < 1 do { i := 1; v := 5 }\nwrite(v)\n",
                 gives("5"), false},
      FoundFault{"what an every sets is lost after it",
                 "As in a while: the variable is unset again after the loop.",
                 "every v := 1 to 3\nwrite(v)\n", gives("3"), false},
      FoundFault{"a generator in a while body is resumed",
                 "The body's statement is bounded and gives one result a turn.",
                 "i := 0\nwhile i < 1 do { i := 1; write(0 to 1) }\n",
                 gives("0\n"), false},
      FoundFault{
          "delay in a while works once",
          "The second turn's `delay` fails, and that ends the program in "
          "silence.",
          "i := 0\nwhile i < 3 do { i := i + 1; write(delay(7)) }\n",
          gives("7\n7\n7\n"), false},
      FoundFault{"a computed default works once",
                 "The second call that leaves the argument out gives nothing.",
                 "procedure p(a := 3 + 4) a + 0 end\np()\np()\n", gives("7"),
                 false},
      FoundFault{"a delayed argument after a plain one",
                 "Once a procedure was called with a plain value, a call of it "
                 "with a delayed one gives nothing.",
                 "procedure p(a) a + 0 end\np(1)\np(delay(7))\n", gives("7"),
                 false},
      FoundFault{"|| adds two numbers",
                 "`||` joins texts; two numbers are added.", "1 || 2\n",
                 gives("12"), false},
      FoundFault{"|| of a text and a number gives nothing",
                 "The number is to be read as its text; the statement fails in "
                 "silence instead.",
                 "\"ab\" || 12\n", gives("ab12"), false},
      FoundFault{"! of a text gives nothing",
                 "Section 5.2: `!s` generates the one-character substrings.",
                 "!\"abc\"\n", gives("a\nb\nc"), false},
      FoundFault{"if resumes a procedure in its condition",
                 "The condition gives one result (section 5.1), but with a "
                 "procedure's generator `then` runs once for each.",
                 "procedure p() 1 to 3 end\nif p() then write(\"x\")\n",
                 gives("x"), false},
      FoundFault{"\\ does not limit a procedure",
                 "`(1 to 5) \\ 2` stops after two, but the same through a "
                 "procedure goes on to the end (section 5.3).",
                 "procedure p() 1 to 5 end\np() \\ 2\n", gives("1\n2"), false},
      FoundFault{"return gives every result of its value",
                 "`return` ends the call with one result; here it generates.",
                 "procedure p() return 1 to 3 end\np()\n", gives("1"), false},
      FoundFault{"&, to and \\ bind otherwise than in Icon",
                 "Section 8.2 goes by Icon's table, where `&` binds loosest: "
                 "this is (1 | 2) & 3.",
                 "1 | 2 & 3\n", gives("3\n3"), false},
      FoundFault{
          "dividing by zero gives 0",
          "`/` and `%` by zero, of whole numbers and fractions, answer 0 "
          "instead of saying that something is wrong.",
          "5 / 0\n", fails("division by zero"), false},
      FoundFault{"% drops fractions", "The remainder of 5.5 by 2 is 1.5.",
                 "5.5 % 2\n", gives("1.5"), false},
      FoundFault{"a sum that is too large gives nothing",
                 "The VM says that the sum overflowed, and the program takes "
                 "that for a failure to backtrack from.",
                 "9223372036854775807 + 1\n", fails("overflow"), false},
      FoundFault{"a sum of a text and a number gives nothing",
                 "An error of the program is hidden as a goal that failed.",
                 "\"a\" + 4\n", fails("not a number"), false},
      FoundFault{"a literal with a radix overflows",
                 "18 hexadecimal digits do not fit, and give -1; the same as a "
                 "plain number is refused.",
                 "16rFFFFFFFFFFFFFFFFFF\n", rejected("out of range"), false},
      FoundFault{"to by 0 is taken",
                 "A step of zero is an error in Icon; without the `\\ 2` "
                 "this never stops.",
                 "(1 to 3 by 0) \\ 2\n", fails("by zero"), false},
      FoundFault{"a second procedure of one name replaces the first",
                 "Nothing says that a name is defined twice.",
                 "procedure p() 1 end\nprocedure p() 2 end\np()\n", rejected(),
                 false},
  };
  return kFound;
}

std::span<const Missing> viconMissing() {
  static const std::array kMissing{
      Missing{"string scanning, `s ? e`", "section 6.1", "\"hello\" ? tab(3)\n",
              "he"},
      Missing{"find, many, upto, match, move and tab", "section 6.2",
              "\"aab\" ? tab(many(\"a\"))\n", "aa"},
      Missing{"&subject and &pos", "section 6.1", "\"hello\" ? write(&pos)\n",
              "1"},
      Missing{"break", "section 5.4",
              "every i := 1 to 9 do { if i = 3 then break; write(i) }\n",
              "1\n2"},
      Missing{"next", "section 5.4",
              "every i := 1 to 3 do { if i = 2 then next; write(i) }\n",
              "1\n3"},
      Missing{"break with a value", "section 5.4",
              "write(while 1 do break 7)\n", "7"},
      Missing{"recursive procedures", "section 5.3, named as a limit",
              "procedure f(n) if n < 2 then 1 else n * f(n - 1) end\nf(5)\n",
              "120"},
      Missing{"not", "section 8.2, Icon's operators", "if not (0 = 1) then 7\n",
              "7"},
      Missing{"power, ^", "section 8.2, Icon's operators", "2 ^ 3\n", "8"},
      Missing{"size, *", "section 8.2, Icon's operators", "*\"abc\"\n", "3"},
      Missing{"null tests, / and \\", "section 8.2, Icon's operators", "\\x\n",
              ""},
      Missing{"subscripts and slices", "section 9.2", "\"abc\"[1:3]\n", "ab"},
      Missing{"lists", "section 5.5", "every write(![1, 2])\n", "1\n2"},
      Missing{"suspend", "section 9.3",
              "procedure g() suspend 1 to 3 end\nevery write(g())\n",
              "1\n2\n3"},
      Missing{"repeat", "std:goal, section 7.2", "repeat { write(1); break }\n",
              "1"},
      Missing{"case", "reserved, not lowered", "case 2 of { 1: 10; 2: 20 }\n",
              "20"},
      Missing{"assignment with an operator", "section 8.2, Icon's operators",
              "x := 5\nx +:= 2\n", "7"},
      Missing{"exchange, :=:", "section 8.2, Icon's operators",
              "x := 1\ny := 2\nx :=: y\nx\n", "2"},
      Missing{"write of several values", "Icon's write",
              "write(\"a\", \"b\")\n", "ab"},
  };
  return kMissing;
}

// -- Vprolog
// ----------------------------------------------------------------------

std::span<const FoundFault> vprologFound() {
  static const std::array kFound{
      FoundFault{"a call of an unknown predicate fails in silence",
                 "A misspelt name gives `false`; through call/1 the same is an "
                 "existence error.",
                 "?- undefined_thing(1).\n", fails("existence error")},
      FoundFault{"an unknown predicate in a rule fails in silence",
                 "As above, where it is harder to see.",
                 "p :- undefined_thing.\n?- p.\n", fails("existence error")},
      FoundFault{"= is read as associative",
                 "`=` is xfx, so this is a syntax error; it is read as an "
                 "equation of an equation and gives false.",
                 "?- a = b = c.\n", rejected()},
      FoundFault{"// takes fractions",
                 "`//` is of whole numbers; 7.5 is cut to 7.",
                 "?- X is 7.5 // 2.\n", fails("type error")},
      FoundFault{"a quote in a quoted atom",
                 "Two quotes stand for one inside quotes.",
                 "?- X = 'don''t'.\n", gives("X = don't")},
      FoundFault{"a character code", "0'a is the number 97.", "?- X = 0'a.\n",
                 gives("X = 97")},
      FoundFault{"a text is not a string",
                 "\"a\" is read as an atom, so string/1 fails on it.",
                 "?- string(\"a\").\n", gives("true")},
  };
  return kFound;
}

std::span<const Missing> vprologMissing() {
  static const std::array kMissing{
      Missing{"*->", "refused by name", "?- (true *-> X = 1 ; X = 2).\n",
              "X = 1"},
      Missing{"catch and throw", "refused by name",
              "?- catch(throw(a), X, true).\n", "X = a"},
      Missing{"halt", "refused by name", "?- halt.\n", ""},
      Missing{"assertz and retract",
              "design/vprolog-dynamic-predicates.md, not yet built",
              "p(1).\n?- assertz(p(2)), p(X).\n", ""},
      Missing{"dynamic", "design/vprolog-dynamic-predicates.md section 3.1",
              ":- dynamic(p/1).\np(1).\n?- p(X).\n", "X = 1"},
      Missing{"power, ** and ^", "standard arithmetic", "?- X is 2 ** 3.\n",
              "X = 8"},
      Missing{"max, min, abs, sign, gcd", "standard arithmetic",
              "?- X is max(1, 2).\n", "X = 2"},
      Missing{"sqrt, truncate, round, float", "standard arithmetic",
              "?- X is truncate(2.5).\n", "X = 2"},
      Missing{"bit operators", "standard arithmetic", "?- X is 5 /\\ 3.\n",
              "X = 1"},
      Missing{"atom_length, atom_chars, atom_codes", "refused by name",
              "?- atom_length(abc, N).\n", "N = 3"},
      Missing{"atom_concat and sub_atom", "refused by name",
              "?- atom_concat(a, b, X).\n", "X = ab"},
      Missing{"atom_number, char_code, number_codes", "refused by name",
              "?- atom_number('12', X).\n", "X = 12"},
      Missing{"upcase_atom", "refused by name", "?- upcase_atom(a, X).\n",
              "X = A"},
      Missing{"string_concat and the string predicates", "refused by name",
              "?- string_concat(\"a\", \"b\", X).\n", "X = ab"},
      Missing{"term_to_atom", "refused by name", "?- term_to_atom(f(a), X).\n",
              "X = f(a)"},
      Missing{"writeq, write_canonical, tab, put_char", "refused by name",
              "?- writeq(a).\n", "true"},
      Missing{"format", "refused by name", "?- format(\"~w\", [a]).\n", "true"},
      Missing{"read", "refused by name", "?- read(X).\n", ""},
      Missing{"nb_setval, b_setval", "refused by name", "?- nb_setval(k, 1).\n",
              "true"},
      Missing{"lambdas, >>", "library(yall)",
              "?- maplist([X]>>(X = 1), [A]).\n", "A = 1"},
      Missing{"op/3", "standard directive",
              ":- op(700, xfx, ===>).\np(a ===> b).\n?- p(X).\n", ""},
      Missing{"grammar rules, -->", "standard syntax",
              "s --> [a].\n?- phrase(s, [a]).\n", "true"},
      Missing{"| for ;", "standard syntax", "?- (X = 1 | X = 2).\n",
              "X = 1\nX = 2"},
  };
  return kMissing;
}

// -- VLACE
// ------------------------------------------------------------------------

std::span<const FoundFault> vlaceFound() {
  static const std::array kFound{
      FoundFault{"what follows the program is ignored",
                 "Text that cannot follow an expression ends the program in "
                 "silence, and the first part answers.",
                 "7 ) 3\n", rejected(), false},
      FoundFault{"a backtick call is cut off",
                 "A function between backticks is an operator (section 5.1). "
                 "The backtick is no token, so all after it is dropped: 7.",
                 "f x y = x - y ;\n7 `f` 2\n", gives("5"), false},
      FoundFault{
          "a guard with a let ends the case",
          "In any alternative but the first, a guard that holds a let, a "
          "function or a case drops that alternative and the rest.",
          "case 0 of 1 => 2 ; n if (let x = 0 in True) => 3 ; _ => 4\n",
          gives("3"), false},
      FoundFault{
          "the same in brackets does not parse",
          "As above, seen as a syntax error.",
          "(case 0 of 1 => 2 ; n if (let x = 0 in True) => 3 ; _ => 4)\n",
          gives("3"), false},
      FoundFault{"a definition loses its generality",
                 "Definitions are typed as one group, so a function that "
                 "another uses at one type works at no other. Each is to be "
                 "general (section 5.5).",
                 "i x = x ;\ng y = i 1 ;\ni \"a\"\n", gives("a"), false},
      FoundFault{"flip of the library is typed for lists only",
                 "The same fault inside std:fun, where `reverse` uses `flip`.",
                 "import \"std:fun\" (flip) ;\nflip (fn a b => a - b) 1 2\n",
                 gives("1"), false},
      FoundFault{"fold and foldl of the library give lists only",
                 "The same: summing a list with them does not type.",
                 "import \"std:fun\" (foldl) ;\n"
                 "foldl (fn a b => a + b) 0 [1, 2]\n",
                 gives("3"), false},
      FoundFault{"a negative number does not parse",
                 "A minus is taken between two values only, so no number can "
                 "begin with one, as `-7` does in section 4.6.",
                 "let x = -1 in x\n", gives("-1"), false},
      FoundFault{"let sees itself",
                 "Section 5.2 keeps that for letrec: the new x is 1 + 1. It is "
                 "a value that needs itself instead.",
                 "let x = 1 in let x = x + 1 in x\n", gives("2"), false},
      FoundFault{"a tail call takes a frame",
                 "Section 6.7 has a tail call reuse the frame, and gives this "
                 "loop; it stops at 512 calls.",
                 "letrec loop = fn n acc => if n == 0 then acc else "
                 "loop (n - 1) (acc + n) in loop 1000 0\n",
                 gives("500500"), false},
      FoundFault{
          "a case that leaves values out is accepted",
          "Section 5.5 has the checker refuse it; it fails when it runs, "
          "if it does.",
          "f x = case x of (Some y) => y ;\n1\n", rejected(), false},
      FoundFault{"a sum that is too large fails",
                 "Section 4.6 has whole numbers wrap around.",
                 "9223372036854775807 + 1\n", gives("-9223372036854775808"),
                 false},
      FoundFault{"a function defined twice",
                 "The first clause is dropped in silence, so this never ends.",
                 "f 0 = 1 ;\nf n = n * f (n - 1) ;\nf 3\n", rejected(), false},
      FoundFault{"a name for a type is not that type",
                 "`type N = Int` makes N another type than Int (section 5.5).",
                 "type N = Int ;\ndata W = W N ;\nW 3\n", gives("W 3"), false},
      FoundFault{"\\u in a character",
                 "Section 4.6 gives '\\u00e9' as a character.", "'\\u00e9'\n",
                 gives("233"), false},
      FoundFault{"a character that is not ASCII",
                 "Section 4.6 has every character; only one of a single byte "
                 "was taken.",
                 "'\xC3\xA9'\n", gives("233"), false},
      FoundFault{"\\u in a text",
                 "The text held a u and the four digits, in silence.",
                 "\"caf\\u00e9\"\n", gives("caf\xC3\xA9"), false},
      FoundFault{"one let binds a name twice",
                 "The last binding won, in silence.",
                 "let x = 1 ; x = 2 in x\n", rejected(), false},
      FoundFault{"a parameter that leaves values out is accepted",
                 "Section 5.5 has the checker refuse a pattern that does not "
                 "fit every value; it failed when it ran.",
                 "f 0 = 1 ;\nf 0\n", rejected(), false},
      FoundFault{"a fold of a long list stops at 512 calls",
                 "Each sum waits for the one before it, and reading the last "
                 "takes a frame for each.",
                 "import \"std:fun\" (foldl) ;\n"
                 "letrec up = fn n xs => if n == 0 then xs else "
                 "up (n - 1) (n : xs) in foldl (fn a b => a + b) 0 "
                 "(up 1000 [])\n",
                 gives("500500"), false},
  };
  return kFound;
}

std::span<const Missing> vlaceMissing() {
  static const std::array kMissing{
      Missing{"records built by name", "section 5.7",
              "data P = P { x :: Int, y :: Int } ;\nP { x = 1, y = 2 }\n",
              "P 1 2"},
      Missing{"record update", "section 5.7",
              "data P = P { x :: Int, y :: Int } ;\n"
              "let p = P 1 2 in p { y = 5 }\n",
              "P 1 5"},
      Missing{"operators as functions", "section 5.1", "(+) 1 2\n", "3"},
      Missing{"composition, `.`", "section 5.1",
              "((fn x => x + 1) . (fn x => x * 2)) 3\n", "7"},
      Missing{"++ of lists", "section 5.1", "[1, 2] ++ [3]\n", "[1, 2, 3]"},
      Missing{"operators of one's own", "sections 5.1 and 5.8",
              "infixl 6 <+> ;\n(<+>) a b = a + b ;\n1 <+> 2\n", "3"},
      Missing{"== of lists, pairs and Bool", "section 5.4", "[1] == [1]\n",
              "True"},
      Missing{"< of texts and characters", "section 5.1", "\"a\" < \"b\"\n",
              "True"},
      Missing{"patterns in let", "section 5.1, binding",
              "let (a, b) = (1, 2) in a + b\n", "3"},
      Missing{"strict bindings, !", "section 6.1", "let !x = 1 in x\n", "1"},
      Missing{"strict fields, !", "section 6.1", "data L = L !Int ;\nL 3\n",
              "L 3"},
      Missing{"seq, fix, curry, uncurry, apply", "section 7.2",
              "import \"std:fun\" (seq) ;\nseq 1 2\n", "2"},
      Missing{"tail and unfold", "section 7.2",
              "import \"std:fun\" (tail) ;\ntail [1, 2]\n", "[2]"},
      Missing{"show", "section 7.4", "show 1\n", "1"},
      Missing{"the prelude without an import", "section 7.4",
              "map (fn x => x + 1) [1]\n", "[2]"},
      Missing{"zip", "section 7.4", "zip [1] [2]\n", "[(1, 2)]"},
      Missing{"div and mod", "section 6.6", "div 7 2\n", "Ok 3"},
      Missing{"toFloat, round, truncate", "section 4.6", "toFloat 3\n", "3"},
      Missing{"abs, min, max, clamp, gcd, pow, sqrt", "section 7.4",
              "max 1 2\n", "2"},
      Missing{"a call into std:math", "section 5.8",
              "import \"std:math\" (abs) ;\nabs 3\n", "3"},
      Missing{"maps: emptyMap, insert, lookup",
              "section 7.4; std:collections was taken out since",
              "import \"std:collections\" (emptyMap) ;\nemptyMap\n", ""},
      Missing{"lines, split, join, toUpper, format", "section 7.4",
              "toUpper \"a\"\n", "A"},
  };
  return kMissing;
}

// -- VPL
// --------------------------------------------------------------------------

std::span<const FoundFault> vplFound() {
  static const std::array kFound{
      FoundFault{"an index that is not finished crashes the program",
                 "`v[` with nothing after it reads through a null pointer, so "
                 "typing it at the prompt ends the session.",
                 "v ← 1 2\nv[\n", rejected(), false},
      FoundFault{"an element beside a value loses the value",
                 "In a list of values, one picked out of a row stands for the "
                 "rest of its row: this gives 6 7.",
                 "v ← 5 6 7\n(v[1]) 9\n", gives("[2] 6 9"), false},
      FoundFault{
          "an element beside a value shows as an address",
          "The other way round, the address of its cell stands where the "
          "6 belongs.",
          "v ← 5 6 7\n9 (v[1])\n", gives("[2] 9 6"), false},
      FoundFault{"what a function answers beside a value",
                 "The same with a function in braces: the 5 is gone.",
                 "({⍵ + 1} 7) 5\n", gives("[2] 8 5"), false},
      FoundFault{"| has its sides the other way round",
                 "`3 | 10` is what is left of 10 divided by 3, and not of 3 "
                 "divided by 10.",
                 "3 | 10\n", gives("[] 1"), false},
      FoundFault{"| of fractions drops the fraction",
                 "Whichever side divides, 2 and 2.5 leave 0.5 or 2 and not 0.",
                 "2 | 2.5\n", gives("[] 0.5"), false},
      FoundFault{"| of a negative number",
                 "The rest of ¯3 by 7 is 4, and the sign is the divisor's.",
                 "7 | ¯3\n", gives("[] 4"), false},
      FoundFault{"enclosing an empty row", "It is to give an empty box.",
                 "⊃ ⊂ ⍳ 0\n", gives("[0]"), false},
      FoundFault{"braces in braces need too many slots",
                 "The third function inside another passes the limit of a "
                 "frame.",
                 "2 {⍵ {⍵ {⍺ + ⍵} ⍺} ⍺} 3\n", gives("[] 5"), false},
      FoundFault{"≢ of a text is 1",
                 "Section 4.4: `≢` of a cell is the length of its content.",
                 "≢ 'abc'\n", gives("[] 3"), false},
      FoundFault{
          "not of a number that is no truth value",
          "`~` takes 0 and 1; 2 gives 0 where `⍸` says that it is wrong.",
          "~ 2\n", fails("domain error"), false},
      FoundFault{"a bracket that is not closed", "It is read as if it were.",
                 "(1 2\n", rejected(), false},
  };
  return kFound;
}

std::span<const Missing> vplMissing() {
  static const std::array kMissing{
      Missing{"a row laid on a dimension", "section 4.3",
              "C ← 1 2 3 4 5 ⍴ d.1\n+/ C\n", "[] 15"},
      Missing{"reshape", "section 3", "2 2 ⍴ 1 2 3 4\n", "[2 2] 1 2 3 4"},
      Missing{"assigning to one place", "section 4.7",
              "A ← 1 2 3\nA[2] ← 99\n+/ A\n", ""},
      Missing{"scrubbing, ⍫", "section 4.7", "A ← 1 2\nT ← ⍟ A\nA ⍫ T\n",
              "[2] 1 2"},
      Missing{"compress, ⌿", "section 4.4", "1 0 1 ⌿ 5 6 7\n", "[2] 5 7"},
      Missing{"membership, ∊", "section 3", "1 ∊ 1 2 3\n", "[] 1"},
      Missing{"match, dyadic ≡", "section 3", "A ← 1 2\nA ≡ A\n", "[] 1"},
      Missing{"key, ⌸", "section 4.6", "1 2 ⌸ 1 2\n", ""},
      Missing{"rank, ⍤", "section 3", "(+/⍤1) 1 2\n", "[] 3"},
      Missing{"transclusions, ⌺", "section 4.7", "⌺ 1 2\n", ""},
      Missing{"⎕READ", "section 4.4", "⎕READ 'a'\n", ""},
      Missing{"⎕SPLIT", "section 4.8", "⎕SPLIT 'a b'\n", "[2] a b"},
      Missing{"printing with ⎕", "section 4", "⎕ 5\n", "[] 5"},
      Missing{"a verb of its own under ¨", "section 4.4", "≢¨ 'ab' 'c'\n",
              "[2] 2 1"},
      Missing{"monadic ⌈ and ⌊", "APL's scalar verbs", "⌈ 2.5\n", "[] 3"},
      Missing{"sign, monadic ×", "APL's scalar verbs", "× ¯3\n", "[] ¯1"},
      Missing{"power", "APL's scalar verbs", "2 ^ 3\n", "[] 8"},
      Missing{"- and ÷ under / and \\", "section 3, reduce", "÷/ 8 2\n",
              "[] 4"},
      Missing{"arithmetic on a table", "section 2", "(1 2 ∘.+ 10 20) + 1\n",
              "[2 2] 12 22 13 23"},
      Missing{"reducing a table", "section 3, reduce", "+/ 1 2 ∘.+ 10 20\n",
              "[2] 32 34"},
      Missing{"enclosing an enclosed value", "section 3.1, named as a limit",
              "⊂ ⊂ 1 2\n", ""},
      Missing{"take of a negative count", "section 3, named as a limit",
              "¯1 ↑ 1 2 3\n", "[1] 3"},
      Missing{"⋄ between statements", "APL's separator", "A ← 1 ⋄ A\n", "[] 1"},
  };
  return kMissing;
}

// -- VQL
// --------------------------------------------------------------------------

std::span<const FoundFault> vqlFound() {
  static const std::array kFound{
      FoundFault{"any, all and none in a loop",
                 "Every turn writes the same cell, so each answer shows what "
                 "the last one was.",
                 "##/+d.i%\"a\"%\"b\";\n"
                 "for $x in ##/+d.i return (any($x, . = \"a\"))\n",
                 gives("true\nfalse"), false},
      FoundFault{"a keyword in braces takes all the memory",
                 "The parser never gets past `if`, and adds a rule for ever.",
                 "##{ if\n", rejected(), false},
      FoundFault{"> before the origin",
                 "`>` alone of the comparisons does not take `##` after it.",
                 "##/+d.i%\"a\";\n##/+d.i[. > ##/+d.i]\n", gives("(nothing)"),
                 false},
      FoundFault{"a condition that begins with a number",
                 "It is read as a place on the rank.",
                 "##/+d.i%\"a\";\n##/+d.i[1 < 2]\n", gives("a"), false},
      FoundFault{"a condition that begins with a signed dimension",
                 "`[d.t]` works, and so does `[not +d.t]`, but this is read as "
                 "a place on the rank.",
                 "##/+d.i%\"a\";\n##/+d.i/+d.t%\"b\";\n##/+d.i[+d.t]\n",
                 gives("a"), false},
      FoundFault{"=> does not keep the context",
                 "Section 4.8.5 has the path stay where it was, and chains two "
                 "of them so. It moves to the new cell, and a test holds it to "
                 "that, so the design or the code is wrong.",
                 "##/+d.i%\"a\";\n##/+d.i/+d.n => 1/+d.m => 2;\n##/+d.i/+d.m\n",
                 gives("2")},
      FoundFault{"a bare number after % is a text",
                 "`%3` compares as a number, but adding to it does not work.",
                 "##/+d.i%3;\nfor $x in ##/+d.i return ($x + 1)\n", gives("4"),
                 false},
      FoundFault{"two bare numbers are joined",
                 "`%3` makes a text, so 3 and 3 give 33 and no error.",
                 "##/+d.i%3;\nfor $x in ##/+d.i return ($x + $x)\n", gives("6"),
                 false},
      FoundFault{"a name that nothing sets is empty",
                 "A misspelt name gives no answer and no error.",
                 "return $nope\n", fails("unknown name"), false},
      FoundFault{
          "% goes the other way on a dimension with a minus",
          "`-d.i%` adds after the origin, where `-d.i =>` adds before it. "
          "Section 2 has the sign count; section 4.5 can be read "
          "otherwise.",
          "##/-d.i%\"a\";\n##/-d.i\n", gives("a")},
      FoundFault{"clauses with nothing after them",
                 "The grammar wants a return, a weave or an if. A `let` alone "
                 "is taken: a session keeps what it names.",
                 "for $x in ##/+d.i\n", rejected(), false},
  };
  return kFound;
}

std::span<const Missing> vqlMissing() {
  static const std::array kMissing{
      Missing{"a quoted key: \"key\" => value", "section 4.8.5",
              "##/\"title\" => \"Hamlet\";\n##/+d.vars/+d.values\n", "Hamlet"},
      Missing{"=> list(…)", "section 4.8.5",
              "##/+d.e => list(\"r1\", \"r2\");\n##/+d.e\n", "r1\nr2"},
      Missing{"creating at a named place", "section 4.5",
              "##/+d.i%\"a\";\n##/+d.i::head%\"z\"\n", "z"},
      Missing{"clones, ><", "section 4.6",
              "##/+d.i%\"a\"%\"b\";\n##/+d.i[1]><##/+d.i[2]\n", ""},
      Missing{"~ with a shape", "section 4.8.2",
              "##/+d.i%\"a\";\n##/+d.i/+d.t%\"b\";\n##/+d.i[. ~ { +d.t }]\n",
              "a"},
      Missing{"part of a shape, $s/d.x and $s[d.x]", "section 4.8.9",
              "let $s := { +d.t: \"q\" } return $s/d.t\n", "q"},
      Missing{"a function that makes a shape from a value", "section 4.8.8",
              "def t($v) := { *, +d.t: $v };\n##/+d.i%\"a\";\n"
              "##/+d.i{ t(\"z\") };\n##/+d.i/+d.t\n",
              "z"},
      Missing{"sort_into by a dimension over cells without it",
              "section 4.8.7; one missing key refuses the whole",
              "##/+d.i%\"a\"%\"b\";\n##/+d.i[1]/+d.t%\"z\";\n"
              "sort_into(##/+d.i, by: +d.t)\n",
              ""},
      Missing{"not in brackets of return", "section 3", "return (not 1 = 2)\n",
              "true"},
      Missing{"not and `and` in any, all and none", "section 4.3",
              "##/+d.i%\"a\";\nreturn (all(##/+d.i, not . = \"b\"))\n", "true"},
      Missing{"cursors, ^ and ^^", "section 4.11.2", "^\n", ""},
      Missing{"root cells of a step, /#", "section 4.11.2", "##/#\n", "home"},
      Missing{"local, topic, citing, btih, system", "section 4.11.2",
              "local(\"/tmp/x\")\n", ""},
      Missing{"another store, ##name", "section 4.9.1; gives nothing",
              "##mem\n", ""},
      Missing{"a hop to a store, /##", "section 4.9.1", "##/##mem\n", ""},
      Missing{"quoting, <~", "section 4.9.3",
              "##/+d.i%\"abc\";\n##/+d.q <~ ##/+d.i.[0, 1]\n", ""},
      Missing{"lens(get:, put:)", "section 4.10.3",
              "return lens(get: \\($x) $x, put: \\($x) $x)\n", ""},
      Missing{"watch without a baseline", "section 4.9.6",
              "watch ##/+d.i { return . }\n", ""},
      Missing{"min, max and sum", "section 4.8.7 uses sum()",
              "return (max(1, 2))\n", "2"},
  };
  return kMissing;
}

} // namespace xanadu::fuzz
