// Colors for code: splits a text into pieces, each with the kind of thing it is.
// c comment, s text, n number, k word of the language, t type, f function, p instruction for the compiler
const words = s => new Set(s.split(" "));
const NUMBER = /(?:0[xX][\da-fA-F']+|(?:\d[\d_']*\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)\w*/y;
const LANGUAGES = {
  python: {
    rules: [["c", /#[^\n]*/y], ["s", /[rbfuRBFU]{0,2}(?:"""[\s\S]*?(?:"""|$)|'''[\s\S]*?(?:'''|$)|"(?:[^"\\\n]|\\[\s\S])*"?|'(?:[^'\\\n]|\\[\s\S])*'?)/y], ["p", /@[\w.]+/y], ["n", NUMBER]], word: /[\p{L}_][\p{L}\p{N}_]*/yu,
    k: words("False None True and as assert async await break class continue def del elif else except finally for from global if import in is lambda nonlocal not or pass raise return try while with yield match case"),
    t: words("int float str bool list dict tuple set complex bytes np self"),
  },
  cpp: {
    rules: [["c", /\/\/[^\n]*|\/\*[\s\S]*?(?:\*\/|$)/y], ["s", /"(?:[^"\\\n]|\\[\s\S])*"?|'(?:[^'\\\n]|\\[\s\S])*'?/y], ["p", /#[ \t]*\w+(?:[ \t]*<[^>\n]*>)?/y], ["n", NUMBER]], word: /[A-Za-z_]\w*/y,
    k: words("alignas alignof auto break case catch class const constexpr const_cast continue decltype default delete do dynamic_cast else enum explicit export extern false final for friend goto if inline mutable namespace new noexcept nullptr operator override private protected public register reinterpret_cast return sizeof static static_assert static_cast struct switch template this thread_local throw true try typedef typeid typename union using virtual volatile while"),
    t: words("bool char double float int long short signed unsigned void size_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t std string vector array complex Orbit Settings quasivol"),
  },
  lean: {
    rules: [["c", /--[^\n]*/y], ["s", /"(?:[^"\\]|\\[\s\S])*"?|'(?:[^'\\\n]|\\.)'/y], ["p", /@\[[^\]\n]*\]?|#\w+/y], ["n", NUMBER]], word: /[\p{L}_][\p{L}\p{N}_'!?]*/yu,
    k: words("abbrev axiom by calc class deriving do else end example extends for from fun have if import in inductive infix infixl infixr instance let macro match mut mutual namespace noncomputable notation open opaque partial postfix prefix private protected rec return section show structure syntax termination_by decreasing_by then theorem try catch unless unsafe universe variable where while with def lemma true false"),
    t: words("Float Nat Int String Bool Char Array List Option IO Unit Prop Type UInt8 UInt16 UInt32 UInt64 USize ByteArray Except Prod Subarray"),
  },
};
// Lean's comments can contain others.
function nested(text, from) {
  let depth = 0;
  for (let i = from; i < text.length; i++) {
    if (text.startsWith("/-", i)) { depth++; i++; } else if (text.startsWith("-/", i)) { i++; if (!--depth) return i + 1; }
  }
  return text.length;
}
// Cuts a text into [kind, text], such as ["word", "def"]. Kinds are the names of the colors in style.css.
export function pieces(text, language) {
  const l = LANGUAGES[language], out = [];
  if (!l) return [["", text]];
  let at = 0, plain = 0;
  const add = (kind, to) => { if (plain < at) out.push(["", text.slice(plain, at)]); out.push([kind, text.slice(at, to)]); plain = at = to; };
  next: while (at < text.length) {
    if (language === "lean" && text.startsWith("/-", at)) { add("c", nested(text, at)); continue; }
    for (const [kind, rule] of l.rules) { rule.lastIndex = at; const m = rule.exec(text); if (m && m[0]) { add(kind, at + m[0].length); continue next; } }
    l.word.lastIndex = at;
    const w = l.word.exec(text)?.[0];
    if (!w) { at += 1; continue; }
    const to = at + w.length, kind = l.k.has(w) ? "k" : l.t.has(w) ? "t" : text[to] === "(" ? "f" : "";
    if (kind) add(kind, to); else at = to;
  }
  if (plain < text.length) out.push(["", text.slice(plain)]);
  return out;
}
export const COMMENT = { python: "#", cpp: "//", lean: "--" };
