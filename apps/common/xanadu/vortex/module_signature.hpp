#pragma once
/**
 * @file module_signature.hpp
 * @brief What an export takes and what it answers, in the one form every
 *        Vortex language writes it in (vortex-module-abi-extensions.md §9.3).
 *
 * A signature is written after the name an import binds, `"Int Int -> Int"`:
 * a type for each argument, then `->` and the answer. With no argument it is
 * the answer alone.
 *
 *     _  Int  Float  Bool  Str   one value; `_` is any value
 *     [Int]                      one list, whole, even when it is empty
 *     (Int, Str)                 a tuple
 *     Tree                       a term of the type of that name
 *     Int*                       several values: passed together as an
 *                                argument, answered one at a time
 *     Int?                       as an answer, at most one
 *
 * An export that knows its types publishes them as an `abi.signature`
 * payload; an import that writes one has every call checked against it
 * (signed_call.hpp).
 */

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zigzag::vortex::abi {

/// The payload that carries an export's signature as its text. Not required:
/// a runtime that ignores it still runs the code.
inline constexpr std::string_view kSignaturePayload     = "abi.signature";
inline constexpr std::uint32_t kSignaturePayloadVersion = 1;

/// How many answers a call gives.
enum class AnswerCount : std::uint8_t { One, AtMostOne, Any };

struct SignatureType {
  enum class Kind : std::uint8_t {
    Any,
    Int,
    Float,
    Bool,
    Str,
    List,     ///< parts: the type of its elements
    Tuple,    ///< parts: the type of each field
    Named,    ///< a term of the type called @p name
    Function, ///< `(A B -> C)`; parts: its parameters, then its answer
  };
  Kind kind{Kind::Any};
  std::string name;
  std::vector<SignatureType> parts;
  /// How many answers a Function gives.
  AnswerCount count{AnswerCount::One};
  friend bool operator==(const SignatureType &,
                         const SignatureType &) = default;
};

struct SignatureParameter {
  SignatureType type;
  /// `T*`: every value of the argument in one call. Otherwise a call runs once
  /// for each value of the argument.
  bool several{false};
  friend bool operator==(const SignatureParameter &,
                         const SignatureParameter &) = default;
};

struct Signature {
  std::vector<SignatureParameter> parameters;
  SignatureType answer;
  AnswerCount count{AnswerCount::One};
  friend bool operator==(const Signature &, const Signature &) = default;
};

/// Reads @p text; the refusal says what is wrong and where.
[[nodiscard]] std::expected<Signature, std::string>
parseSignature(std::string_view text);

[[nodiscard]] std::string typeText(const SignatureType &type);
/// The text parseSignature reads back as @p signature.
[[nodiscard]] std::string signatureText(const Signature &signature);

/// Whether an import may call an export of signature @p exported as
/// @p imported: each argument it passes is one the export takes, and what it
/// expects back is what the export answers, the first of several, or the
/// several as one list. Why not, or nothing. `_` agrees with every type on
/// either side.
[[nodiscard]] std::optional<std::string>
signatureConflict(const Signature &exported, const Signature &imported);

/// One name of an import list, as every language writes it:
/// `add as plus "Int Int -> Int"`, the rename and the signature optional.
struct ImportedName {
  /// The export's name.
  std::string name;
  /// What this program calls it; the export's name when it wrote no other.
  std::string local;
  /// The signature's text, empty when the program wrote none.
  std::string signature;

  explicit ImportedName(std::string exported)
      : name(std::move(exported)), local(name) {}
  friend bool operator==(const ImportedName &, const ImportedName &) = default;
};

} // namespace zigzag::vortex::abi
