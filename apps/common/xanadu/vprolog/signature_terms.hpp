/**
 * @file signature_terms.hpp
 * @brief Reads a predicate's signature from terms.
 *
 * `:- signature(adder(int, (int -> int))).` declares what adder/2 takes and
 * what it answers in its last argument. A type is a term, so the parser that
 * reads the program reads it too:
 *
 *     _  int  float  bool  str   one value; a variable is any value
 *     [int]                      a list
 *     (int, str)                 a tuple
 *     'Tree'                     a term of the type of that name
 *     (int, int -> int)          a function; ([] -> int) takes nothing
 *     many(int)  maybe(int)      as an answer, several or at most one
 */
#ifndef COMMON_XANADU_VPROLOG_SIGNATURE_TERMS_HPP
#define COMMON_XANADU_VPROLOG_SIGNATURE_TERMS_HPP

#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vprolog/ast.hpp"

namespace xanadu::vprolog {

/// The signature that @p head, a predicate's name with a type for each
/// argument, declares: its last argument is the answer. Throws LogicRefusal
/// for a term that is no type.
[[nodiscard]] zigzag::vortex::abi::Signature signatureOf(const Compound &head);

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_SIGNATURE_TERMS_HPP
