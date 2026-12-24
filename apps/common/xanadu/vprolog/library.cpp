/**
 * @file library.cpp
 * @brief Prolog's library, written in Prolog.
 *
 * What a clause cannot say (a branch, a call of a goal held in a term,
 * findall/3, a type test, the standard order) is a goal the logic compiler
 * emits; logic_compile_library.cpp lists them. '$sort' is std:list's sort
 * under a compare rule of std:logic, and '$predsort' the same sort under the
 * program's own predicate.
 */
#include "common/xanadu/vprolog/library.hpp"

#include <set>
#include <string>

#include "common/xanadu/vprolog/parser.hpp"

namespace xanadu::vprolog {

namespace {

constexpr std::string_view kLibrary = R"PROLOG(
% -- terms
functor(T, N, A) :- nonvar(T), !, ( compound(T) -> '$functor'(T, N, A) ; N = T, A = 0 ).
functor(T, N, A) :- ( A =:= 0 -> T = N ; '$fresh'(A, As), '$make'(N, As, T) ).
'$fresh'(N, L) :- ( N =:= 0 -> L = [] ; L = [_|T], M is N - 1, '$fresh'(M, T) ).
arg(I, T, A) :- '$args'(T, As), nth1(I, As, A).
T =.. L :- nonvar(T), !, ( compound(T) -> '$functor'(T, N, _), '$args'(T, As), L = [N|As] ; L = [T] ).
T =.. [N|As] :- ( As == [] -> T = N ; '$make'(N, As, T) ).
copy_term(T, C) :- findall(T, true, [C]).
ground(T) :- term_variables(T, []).
is_list(L) :- nonvar(L), '$is_list'(L).
'$is_list'([]) :- !.
'$is_list'([_|T]) :- nonvar(T), '$is_list'(T).
term_variables(T, Vs) :- '$variables'(T, [], Rs), reverse(Rs, Vs).
'$variables'(T, Vs, Rs) :- var(T), !, ( '$has'(T, Vs) -> Rs = Vs ; Rs = [T|Vs] ).
'$variables'(T, Vs, Rs) :- '$args'(T, As), '$variables_of'(As, Vs, Rs).
'$variables_of'([], Vs, Vs).
'$variables_of'([A|As], Vs, Rs) :- '$variables'(A, Vs, Us), '$variables_of'(As, Us, Rs).
'$has'(X, [Y|Ys]) :- ( X == Y -> true ; '$has'(X, Ys) ).

% -- counting
between(L, H, X) :- integer(X), !, X >= L, ( H == inf -> true ; X =< H ).
between(L, H, X) :- H == inf, !, '$from'(L, X).
between(L, H, X) :- L =< H, '$between'(L, H, X).
'$between'(L, H, X) :- ( L =:= H -> X = L ; ( X = L ; M is L + 1, '$between'(M, H, X) ) ).
'$from'(L, L).
'$from'(L, X) :- M is L + 1, '$from'(M, X).
succ(X, Y) :- ( nonvar(X) -> X >= 0, Y is X + 1 ; Y > 0, X is Y - 1 ).
plus(X, Y, Z) :- ( var(Z) -> Z is X + Y ; var(Y) -> Y is Z - X ; X is Z - Y ).

% -- all solutions
findall(T, G, L, R) :- findall(T, G, S), append(S, R, L).
aggregate_all(count, G, C) :- !, findall(x, G, L), length(L, C).
aggregate_all(sum(E), G, S) :- !, findall(E, G, L), sum_list(L, S).
aggregate_all(bag(E), G, L) :- !, findall(E, G, L).
aggregate_all(set(E), G, L) :- !, findall(E, G, B), sort(B, L).
aggregate_all(max(E, W), G, max(M, V)) :- !, findall(E - W, G, [H|T]), '$best'(T, 1, H, M - V).
aggregate_all(min(E, W), G, min(M, V)) :- !, findall(E - W, G, [H|T]), '$best'(T, -1, H, M - V).
aggregate_all(max(E), G, M) :- !, findall(E, G, L), max_list(L, M).
aggregate_all(min(E), G, M) :- findall(E, G, L), min_list(L, M).
'$best'([], _, B, B).
'$best'([E - W|T], S, F - V, B) :- ( S * E > S * F -> '$best'(T, S, E - W, B) ; '$best'(T, S, F - V, B) ).
bagof(T, G, L) :- '$witness'(G, T, H, Vs), '$bagof'(Vs, T, H, L).
'$bagof'([], T, G, L) :- !, findall(T, G, L), L \== [].
'$bagof'(Vs, T, G, L) :- W =.. [v|Vs], findall(W - T, G, Ps), Ps \== [],
  '$sort'(compare_keys, Ps, Ss), '$groups'(Ss, Gs), member(W - L, Gs).
setof(T, G, S) :- bagof(T, G, L), sort(L, S).
'$witness'(G, T, H, Vs) :- '$unbind'(G, [T], H, Bs), term_variables(H, As), term_variables(Bs, Ks), '$without'(As, Ks, Vs).
'$unbind'(G, Bs, G, Bs) :- var(G), !.
'$unbind'(V ^ G, Bs, H, Cs) :- !, '$unbind'(G, [V|Bs], H, Cs).
'$unbind'(G, Bs, G, Bs).
'$without'([], _, []).
'$without'([V|Vs], Ks, Rs) :- ( '$has'(V, Ks) -> Rs = Us ; Rs = [V|Us] ), '$without'(Vs, Ks, Us).
'$groups'([], []).
'$groups'([W - T|Ps], [W - [T|Ts]|Gs]) :- '$same'(Ps, W, Ts, Rs), '$groups'(Rs, Gs).
'$same'([V - T|Ps], W, Ts, Rs) :- V == W, !, Ts = [T|Us], '$same'(Ps, W, Us, Rs).
'$same'(Rs, _, [], Rs).

% -- lists
length(L, N) :- '$length'(L, 0, N).
'$length'(L, A, N) :- var(L), !, ( nonvar(N) -> M is N - A, M >= 0, '$fresh'(M, L) ; '$grow'(L, A, N) ).
'$length'([], N, N).
'$length'([_|T], A, N) :- B is A + 1, '$length'(T, B, N).
'$grow'([], N, N).
'$grow'([_|T], A, N) :- B is A + 1, '$grow'(T, B, N).
memberchk(X, L) :- once(member(X, L)).
reverse(L, R) :- '$reverse'(L, [], R).
'$reverse'([], R, R).
'$reverse'([H|T], A, R) :- '$reverse'(T, [H|A], R).
nth0(I, L, E) :- '$nth'(I, L, E, 0).
nth1(I, L, E) :- '$nth'(I, L, E, 1).
'$nth'(I, L, E, B) :- integer(I), !, I >= B, N is I - B, '$at'(L, N, E).
'$nth'(I, L, E, B) :- var(I), '$each'(L, E, B, I).
'$at'([H|T], N, E) :- ( N =:= 0 -> E = H ; M is N - 1, '$at'(T, M, E) ).
'$each'([E|_], E, I, I).
'$each'([_|T], E, N, I) :- M is N + 1, '$each'(T, E, M, I).
last([H|T], X) :- '$last'(T, H, X).
'$last'([], X, X).
'$last'([H|T], _, X) :- '$last'(T, H, X).
select(X, [X|T], T).
select(X, [H|T], [H|R]) :- select(X, T, R).
permutation([], []).
permutation(L, [H|T]) :- select(H, L, R), permutation(R, T).
flatten(L, F) :- '$flatten'(L, [], F).
'$flatten'(X, T, F) :- var(X), !, F = [X|T].
'$flatten'([], T, F) :- !, F = T.
'$flatten'([H|R], T, F) :- !, '$flatten'(R, T, G), '$flatten'(H, G, F).
'$flatten'(X, T, [X|T]).
numlist(L, H, R) :- L =< H, '$numlist'(L, H, R).
'$numlist'(L, H, [L|T]) :- ( L =:= H -> T = [] ; M is L + 1, '$numlist'(M, H, T) ).
sum_list(L, S) :- '$sum'(L, 0, S).
sumlist(L, S) :- '$sum'(L, 0, S).
'$sum'([], S, S).
'$sum'([H|T], A, S) :- B is A + H, '$sum'(T, B, S).
max_list([H|T], M) :- N is H, '$extreme'(T, 1, N, M).
min_list([H|T], M) :- N is H, '$extreme'(T, -1, N, M).
'$extreme'([], _, M, M).
'$extreme'([H|T], S, A, M) :- B is H, ( S * B > S * A -> '$extreme'(T, S, B, M) ; '$extreme'(T, S, A, M) ).
list_to_set(L, S) :- '$set'(L, [], S).
'$set'([], _, []).
'$set'([H|T], Seen, S) :- ( '$has'(H, Seen) -> S = R ; S = [H|R] ), '$set'(T, [H|Seen], R).
delete([], _, []).
delete([H|T], X, R) :- ( H \= X -> R = [H|S] ; R = S ), delete(T, X, S).
subtract([], _, []).
subtract([H|T], L, R) :- ( memberchk(H, L) -> R = S ; R = [H|S] ), subtract(T, L, S).
intersection([], _, []).
intersection([H|T], L, R) :- ( memberchk(H, L) -> R = [H|S] ; R = S ), intersection(T, L, S).
union([], L, L).
union([H|T], L, R) :- ( memberchk(H, L) -> R = S ; R = [H|S] ), union(T, L, S).
exclude(_, [], []).
exclude(P, [H|T], R) :- ( call(P, H) -> R = S ; R = [H|S] ), exclude(P, T, S).
include(_, [], []).
include(P, [H|T], R) :- ( call(P, H) -> R = [H|S] ; R = S ), include(P, T, S).
partition(_, [], [], []).
partition(P, [H|T], I, E) :- ( call(P, H) -> I = [H|J], E = F ; I = J, E = [H|F] ), partition(P, T, J, F).
maplist(_, []).
maplist(G, [A|As]) :- call(G, A), maplist(G, As).
maplist(_, [], []).
maplist(G, [A|As], [B|Bs]) :- call(G, A, B), maplist(G, As, Bs).
maplist(_, [], [], []).
maplist(G, [A|As], [B|Bs], [C|Cs]) :- call(G, A, B, C), maplist(G, As, Bs, Cs).
maplist(_, [], [], [], []).
maplist(G, [A|As], [B|Bs], [C|Cs], [D|Ds]) :- call(G, A, B, C, D), maplist(G, As, Bs, Cs, Ds).
foldl(G, L, A, R) :- '$foldl'(L, G, A, R).
'$foldl'([], _, R, R).
'$foldl'([X|Xs], G, A, R) :- call(G, X, A, B), '$foldl'(Xs, G, B, R).
foldl(G, L, M, A, R) :- '$foldl'(L, M, G, A, R).
'$foldl'([], [], _, R, R).
'$foldl'([X|Xs], [Y|Ys], G, A, R) :- call(G, X, Y, A, B), '$foldl'(Xs, Ys, G, B, R).
foldl(G, L, M, N, A, R) :- '$foldl'(L, M, N, G, A, R).
'$foldl'([], [], [], _, R, R).
'$foldl'([X|Xs], [Y|Ys], [Z|Zs], G, A, R) :- call(G, X, Y, Z, A, B), '$foldl'(Xs, Ys, Zs, G, B, R).
pairs_keys_values([], [], []).
pairs_keys_values([K - V|Ps], [K|Ks], [V|Vs]) :- pairs_keys_values(Ps, Ks, Vs).
pairs_keys([], []).
pairs_keys([K - _|Ps], [K|Ks]) :- pairs_keys(Ps, Ks).
pairs_values([], []).
pairs_values([_ - V|Ps], [V|Vs]) :- pairs_values(Ps, Vs).

% -- order
msort(L, S) :- '$sort'(compare, L, S).
sort(L, S) :- '$sort'(compare, L, M), '$once_each'(M, S).
'$once_each'([], []).
'$once_each'([H|T], [H|R]) :- '$skip'(T, H, U), '$once_each'(U, R).
'$skip'([H|T], X, U) :- H == X, !, '$skip'(T, X, U).
'$skip'(U, _, U).
keysort(L, S) :- '$sort'(compare_keys, L, S).
sort(K, O, L, S) :- '$keyed'(L, K, Ps), '$sort_by'(O, Ps, Qs), pairs_values(Qs, S).
'$keyed'([], _, []).
'$keyed'([X|Xs], K, [Y - X|Ps]) :- ( K =:= 0 -> Y = X ; arg(K, X, Y) -> true ), '$keyed'(Xs, K, Ps).
'$sort_by'(@=<, L, S) :- '$sort'(compare_keys, L, S).
'$sort_by'(@>=, L, S) :- '$sort'(compare_keys_down, L, S).
'$sort_by'(@<, L, S) :- '$sort'(compare_keys, L, M), '$first_keys'(M, S).
'$sort_by'(@>, L, S) :- '$sort'(compare_keys_down, L, M), '$first_keys'(M, S).
'$first_keys'([], []).
'$first_keys'([K - V|T], [K - V|R]) :- '$skip_key'(T, K, U), '$first_keys'(U, R).
'$skip_key'([K - _|T], J, U) :- K == J, !, '$skip_key'(T, J, U).
'$skip_key'(U, _, U).
predsort(P, L, S) :- '$predsort'(P, L, S).
)PROLOG";

} // namespace

std::string_view librarySource() noexcept { return kLibrary; }

bool isLibraryPredicate(const std::string_view name) {
  static const auto names = [] {
    std::set<std::string, std::less<>> found;
    Parser parser(kLibrary);
    for (const auto &clause : parser.parseProgram().clauses) {
      if (const auto *head = clause.head.asCompound())
        found.insert(head->functor);
      else if (const auto *atom = clause.head.asAtom())
        found.insert(atom->name);
    }
    return found;
  }();
  return names.contains(name);
}

} // namespace xanadu::vprolog
