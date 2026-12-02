// Provenance checker — the language-aware tokeniser (used by scripts/check-provenance.mjs and its workers).
//
// The aim is ONE token vocabulary for C, C++, ObjC, Go, JS/TS, Swift, Kotlin, Java, C# and Python, so that a
// function ported from Go to C++ (or JS to Swift) tokenises the same way. Identifiers are all the token `I`,
// string literals `S`, numbers keep their VALUE (1.0f, 1 and 0x1 are the same token), and everything that only
// differs between languages — types, declaration keywords, parentheses, braces, semicolons, casts, `Math.`/
// `math.`/`std::` prefixes, `sinf` vs `sin` vs `math.Sin` — is either dropped or mapped to one spelling.
//
// Separately from the token stream it returns the numeric constants (rounded to 6 significant figures) and
// the string literals, each with its line, for the constant-set and verbatim-string passes.

export const LEXER_VERSION = 14;

const DROP_WORDS = new Set(`char short int long float double void bool boolean signed unsigned auto const constexpr
static inline volatile register extern mutable size_t ssize_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t
int64_t uint8_t uint16_t uint32_t uint64_t u8 u16 u32 u64 i8 i16 i32 i64 f32 f64 uint int8 int16 int32 int64 uint8 uint16
uint32 uint64 float32 float64 complex64 complex128 byte rune string String Int UInt Int8 Int16 Int32 Int64 UInt8 UInt16
UInt32 UInt64 Float Double Float32 Float64 Bool CGFloat Character number any unknown never Number Long Short Byte Char
Boolean Unit Void IntArray FloatArray DoubleArray ByteArray ShortArray LongArray UByteArray Float32Array Float64Array
Int16Array Int32Array Uint8Array Uint16Array Uint32Array Int8Array Uint8ClampedArray var let val func function fun fn
def struct class enum union typedef typename template namespace using public private protected internal fileprivate
open final override virtual abstract export async await readonly declare interface implements extends package import
lateinit companion new delete super mutating nonmutating inout throws rethrows noexcept explicit friend restrict
__restrict __restrict__ __inline __inline__ __attribute__ __forceinline force_inline FORCE_INLINE ALWAYS_INLINE
static_cast reinterpret_cast const_cast dynamic_cast as is pass lambda where defer weak strong unowned lazy optional
required convenience dynamic indirect associatedtype some sealed data_class suspend tailrec operator infix vararg
external expect actual crossinline noinline reified out typealias get set willSet didSet throw__ volatile__ _Bool
uint_fast8_t uint_fast16_t uint_fast32_t int_fast16_t int_fast32_t float_t double_t cfloat cdouble`.split(/\s+/).filter(Boolean));

const MAP_WORDS = new Map(Object.entries({
  True: 'true', TRUE: 'true', YES: 'true', False: 'false', FALSE: 'false', NO: 'false',
  NULL: 'null', nullptr: 'null', nil: 'null', None: 'null', undefined: 'null',
  elif: 'else if', guard: 'if', when: 'switch', range: 'in', and: '&&', or: '||', not: '!',
  repeat: 'do', foreach: 'for', fallthrough: 'break',
  M_PI: 'PI', PI: 'PI', Pi: 'PI', pi: 'PI', M_PI_2: 'PI_2', M_PI_4: 'PI_4', M_2PI: 'TWO_PI', TWO_PI: 'TWO_PI',
  M_SQRT2: 'SQRT2', SQRT2: 'SQRT2', M_SQRT1_2: 'SQRT1_2', SQRT1_2: 'SQRT1_2', M_E: 'E_', M_LN2: 'LN2', LN2: 'LN2',
  M_LN10: 'LN10', LN10: 'LN10', M_LOG10E: 'LOG10E', minOf: 'min', maxOf: 'max', coerceAtMost: 'min', coerceAtLeast: 'max',
}));

// keywords kept as themselves (control flow is the skeleton that survives a port)
const KEEP_WORDS = new Set(`if else for while do switch case default break continue return goto try catch throw finally
sizeof in true false null go select yield`.split(/\s+/));

// namespaces whose `X.` / `X::` prefix is dropped: Math.sin == math.Sin == std::sin == sin
const NS_DROP = new Set(['Math', 'math', 'std', 'kotlin', 'Foundation', 'simd', 'cmath', 'Darwin', 'this', 'self',
  'Self', 'Float', 'Double', 'Int', 'Number', 'numpy', 'np', 'cmplx', 'bits', 'binary', 'strconv']);
// `.toFloat()` and friends are casts
const CAST_METHODS = new Set(['toFloat', 'toDouble', 'toInt', 'toLong', 'toShort', 'toByte', 'toUInt', 'toUByte',
  'toULong', 'toUShort', 'roundToInt', 'roundToLong']);

const MATH = new Map();
for (const m of ['sin', 'cos', 'tan', 'asin', 'acos', 'atan', 'atan2', 'sinh', 'cosh', 'tanh', 'exp', 'exp2', 'log',
  'log10', 'log2', 'log1p', 'expm1', 'sqrt', 'cbrt', 'pow', 'abs', 'floor', 'ceil', 'round', 'trunc', 'hypot', 'min',
  'max', 'sign', 'signum', 'isnan', 'isfinite', 'isinf', 'copysign']) MATH.set(m, m);
for (const [a, b] of [['fabs', 'abs'], ['cabs', 'abs'], ['fmin', 'min'], ['fmax', 'max'], ['fmod', 'mod'],
  ['lrint', 'round'], ['lround', 'round'], ['llround', 'round'], ['rint', 'round'], ['nearbyint', 'round'],
  ['mod', 'mod'], ['rem', 'mod'], ['remainder', 'mod'], ['isNaN', 'isnan'], ['isFinite', 'isfinite'],
  ['inv', 'inv']]) MATH.set(a, b);

function canonMath(id) {
  const l = id.toLowerCase();
  if (MATH.has(l)) return MATH.get(l);
  if ((l.endsWith('f') || l.endsWith('l')) && MATH.has(l.slice(0, -1))) return MATH.get(l.slice(0, -1));
  return null;
}

// ---------------------------------------------------------------------------------------------------- numbers
export function canonNumber(raw) {
  let s = raw.replace(/_/g, '').replace(/'/g, '');
  let v;
  if (/^0[xX]/.test(s)) {
    s = s.replace(/[uUlL]+$/, '');
    if (/[pP]/.test(s)) { v = parseFloat(s); if (!Number.isFinite(v)) return null; }
    else {
      try { const b = BigInt(s); if (b > BigInt(Number.MAX_SAFE_INTEGER)) return 'x' + b.toString(16); v = Number(b); }
      catch { return null; }
    }
  } else if (/^0[bB]/.test(s)) {
    s = s.replace(/[uUlL]+$/, '');
    try { v = Number(BigInt(s)); } catch { return null; }
  } else if (/^0[oO]/.test(s)) {
    try { v = Number(BigInt(s)); } catch { return null; }
  } else {
    s = s.replace(/[uUlLfFdD]+$/, '');
    if (/^0[0-7]+$/.test(s)) v = parseInt(s, 8);           // C octal
    else v = Number(s);
    if (!Number.isFinite(v)) return null;
  }
  if (Number.isInteger(v)) return Math.abs(v) < 1e15 ? String(v) : v.toPrecision(6);
  let p = Number(v.toPrecision(6));
  return String(p);
}

const TRIVIAL = new Set();
for (let i = -16; i <= 64; i++) TRIVIAL.add(String(i));
for (let i = 0; i <= 64; i++) { TRIVIAL.add(String(2 ** i)); TRIVIAL.add(String(2 ** i - 1)); TRIVIAL.add(String(-(2 ** i))); }
for (const s of ['0.5', '0.25', '0.75', '0.125', '1.5', '2.5', '0.1', '0.01', '0.001', '0.0001', '1e-05', '1e-06', '1e-07',
  '1e-08', '1e-09', '1e-10', '1e-12', '1e-15', '1e-20', '1e-30', '100', '1000', '10000', '100000', '1000000', '1e+06',
  '1e+07', '1e+08', '1e+09', '10000000', '100000000', '1000000000', '360', '180', '90', '270', '3.14159', '6.28319',
  '1.5708', '0.785398', '1.41421', '0.707107', '2.71828', '0.693147', '2.30259', '0.434294', '57.2958', '0.0174533',
  '0.2', '0.3', '0.4', '0.6', '0.7', '0.8', '0.9', '0.05', '0.02', '0.002', '0.005', '0.0005', '20', '30', '40', '50',
  '60', '70', '80', '96', '99', '120', '200', '250', '300', '400', '500', '600', '750', '800', '1024', '2048', '4096',
  '1e-06', '1e-09', '0.333333', '0.666667', '0.0625', '0.03125', '1.25', '0.95', '0.99', '0.999', '0.9999', '1.1', '1.2',
  '1.05', '0.98', '0.9', '3', '1000', '44100', '48000', '24000', '12000', '8000', '16000', '96000', '192000', '11025',
  '22050', '32000', '3600', '86400', '1e+03', '1e+04', '1e+05', '65535', '32767', '-32768', '127', '-128', '255', '256',
  '32768', '0.000001', '1e-3', '1e3', '86400000', '3600000', '60000', '1440', '24', '365', '366', '12', '7', '31', '28',
  '29', '30.0', '1e+10', '1e+12', '1e+15', '1e+30', '3.4e+38', '1.17549e-38', '2.22045e-16', '1.19209e-07',
  '4294967295', '2147483647', '-2147483648', '4294967296', '0xffffffff', '0xff', '0xffff', '9.81', '299792458',
  '6371', '6.371e+06', '6378.14', '6378137', '1852', '0.3048', '3.28084', '1.60934', '0.539957', '273.15']) TRIVIAL.add(s);

export function isTrivialConst(c) { return TRIVIAL.has(c); }

// ---------------------------------------------------------------------------------------------------- lexer
const OPS = ['>>>=', '<<=', '>>=', '>>>', '===', '!==', '...', '..<', '->', '=>', '::', ':=', '==', '!=', '<=', '>=',
  '&&', '||', '++', '--', '+=', '-=', '*=', '/=', '%=', '&=', '|=', '^=', '<<', '>>', '?.', '??', '!!', '**', '..'];

export function langOf(path) {
  const m = /\.([A-Za-z0-9]+)$/.exec(path); const e = m ? m[1].toLowerCase() : '';
  if (e === 'py') return 'py';
  if (['c', 'h', 'cc', 'cpp', 'cxx', 'hh', 'hpp', 'hxx', 'm', 'mm', 'ino'].includes(e)) return 'c';
  if (e === 'go') return 'go';
  if (e === 'swift') return 'swift';
  if (e === 'kt' || e === 'kts') return 'kt';
  if (e === 'java' || e === 'cs') return 'java';
  return 'js';
}

/**
 * Tokenise one source file.
 * returns { toks: string[], lines: Int32Array, consts: [value, line][], strings: [text, line][], nLines }
 */
export function lex(src, lang) {
  const toks = []; const lines = []; const consts = []; const strings = [];
  const n = src.length; let i = 0; let line = 1; let atLineStart = true;
  const isC = lang === 'c', isPy = lang === 'py', isGo = lang === 'go';
  let skipImportBlock = false;    // Go: import ( ... )
  let skipLine = -1;              // drop the rest of this line (import/include/package)
  const push = (t, ln) => { if (ln === skipLine) return; toks.push(t); lines.push(ln); };

  while (i < n) {
    const c = src.charCodeAt(i);
    // newline / whitespace
    if (c === 10) { line++; i++; atLineStart = true; continue; }
    if (c === 32 || c === 9 || c === 13 || c === 12 || c === 11) { i++; continue; }

    // comments
    if (c === 47 /* / */ && !isPy) {
      const d = src.charCodeAt(i + 1);
      if (d === 47) { while (i < n && src.charCodeAt(i) !== 10) i++; continue; }
      if (d === 42) {
        i += 2;
        while (i < n && !(src.charCodeAt(i) === 42 && src.charCodeAt(i + 1) === 47)) { if (src.charCodeAt(i) === 10) line++; i++; }
        i += 2; continue;
      }
    }
    if (c === 35 /* # */) {
      if (isPy) { while (i < n && src.charCodeAt(i) !== 10) i++; continue; }
      if (isC && atLineStart) {
        // preprocessor: keep a #define's BODY (it is a constant declaration), drop everything else
        let j = i + 1; while (src[j] === ' ' || src[j] === '\t') j++;
        const m = /^[a-z_]+/.exec(src.slice(j, j + 16)); const dir = m ? m[0] : '';
        if (dir === 'define') {
          j += 6; while (src[j] === ' ' || src[j] === '\t') j++;
          while (j < n && /[A-Za-z0-9_]/.test(src[j])) j++;   // the macro name
          if (src[j] === '(') { while (j < n && src[j] !== ')' && src[j] !== '\n') j++; j++; }
          i = j; atLineStart = false; continue;                  // the body lexes as ordinary tokens
        }
        // skip the directive incl. backslash continuations
        while (i < n) {
          if (src.charCodeAt(i) === 10) { if (src.charCodeAt(i - 1) === 92 || (src.charCodeAt(i - 1) === 13 && src.charCodeAt(i - 2) === 92)) { line++; i++; continue; } break; }
          i++;
        }
        continue;
      }
      i++; continue;
    }
    if (c === 92 /* \ line continuation */) { i++; continue; }
    atLineStart = false;

    // C++ raw string R"delim( … )delim" (also u8R/LR): one string, whatever quotes it holds
    if (isC && c === 82 /* R */ && src[i + 1] === '"' && !/[A-Za-z0-9_]/.test(src[i - 1] || '')) {
      const open = src.indexOf('(', i + 2);
      if (open > 0 && open - i < 20) {
        const delim = ')' + src.slice(i + 2, open) + '"';
        const end = src.indexOf(delim, open);
        if (end > 0) {
          const body = src.slice(open + 1, end); const startLine = line;
          for (let q = open; q < end; q++) if (src.charCodeAt(q) === 10) line++;
          i = end + delim.length; push('S', startLine); if (startLine !== skipLine) strings.push([body, startLine]);
          continue;
        }
      }
    }
    // JS/TS template literal: `…${ expr with `nested` templates }…` is ONE string
    if (c === 96 && lang === 'js') {
      const startLine = line;
      const end = skipTemplate(src, i + 1);
      const body = src.slice(i + 1, Math.max(i + 1, end - 1));
      for (let q = i; q < end; q++) if (src.charCodeAt(q) === 10) line++;
      i = end;
      push('S', startLine); if (startLine !== skipLine) strings.push([body, startLine]);
      continue;
    }
    // strings
    if (c === 34 || c === 39 || c === 96) {
      const startLine = line; let q = src[i]; let triple = false;
      if ((isPy || lang === 'swift' || lang === 'kt' || lang === 'java') && src.startsWith(q + q + q, i)) { triple = true; i += 3; }
      else i++;
      let s = '';
      while (i < n) {
        const ch = src[i];
        if (triple) { if (src.startsWith(q + q + q, i)) { i += 3; break; } }
        else if (ch === q) { i++; break; }
        if (ch === '\\' && !(isGo && q === '`')) { s += ch + (src[i + 1] || ''); if (src[i + 1] === '\n') line++; i += 2; continue; }
        if (ch === '\n') { line++; if (!triple && q !== '`') { break; } }
        s += ch; i++;
      }
      if (c === 39 && !isPy && lang !== 'js' && s.length <= 4) { push('S', startLine); continue; }   // char literal
      push('S', startLine);
      if (startLine !== skipLine) strings.push([s, startLine]);
      continue;
    }

    // numbers
    if ((c >= 48 && c <= 57) || (c === 46 && src.charCodeAt(i + 1) >= 48 && src.charCodeAt(i + 1) <= 57)) {
      let j = i;
      if (src[j] === '0' && /[xXbBoO]/.test(src[j + 1] || '')) { j += 2; while (j < n && /[0-9a-fA-F_'pP.]/.test(src[j])) { if ((src[j] === 'p' || src[j] === 'P') && /[+-]/.test(src[j + 1])) j++; j++; } }
      else {
        while (j < n && /[0-9_'.]/.test(src[j])) { if (src[j] === '.' && src[j + 1] === '.') break; j++; }
        if (/[eE]/.test(src[j] || '') && /[0-9+-]/.test(src[j + 1] || '')) { j += 2; while (j < n && /[0-9]/.test(src[j])) j++; }
      }
      while (j < n && /[uUlLfFdD]/.test(src[j]) && !/[A-Za-z0-9_]/.test(src[j + 1] || '') || (j < n && /[uUlL]/.test(src[j]) && /[uUlL]/.test(src[j + 1] || ''))) j++;
      const raw = src.slice(i, j); i = j;
      const v = canonNumber(raw);
      if (v === null) { push('N?', line); continue; }
      push('#' + v, line);
      if (line !== skipLine) consts.push([v, line]);
      continue;
    }

    // identifiers
    if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95 || c === 36) {
      let j = i + 1;
      while (j < n) { const d = src.charCodeAt(j); if ((d >= 65 && d <= 90) || (d >= 97 && d <= 122) || (d >= 48 && d <= 57) || d === 95 || d === 36) j++; else break; }
      const id = src.slice(i, j); i = j;
      // line-dropping statements
      if ((id === 'import' || id === 'package' || id === 'using' || (isPy && id === 'from')) && toks.length >= 0) {
        if (isGo && id === 'import') { let k = i; while (src[k] === ' ') k++; if (src[k] === '(') { skipImportBlock = true; } }
        if (id !== 'using' || /^\s*namespace\b/.test(src.slice(i, i + 20)) || isC) { skipLine = line; }
        continue;
      }
      if (id === 'require' && src[i] === '(') { skipLine = line; continue; }
      push(id, line);
      continue;
    }

    // operators
    let op = null;
    for (const o of OPS) if (src.startsWith(o, i)) { op = o; break; }
    if (!op) op = src[i];
    i += op.length;
    if (skipImportBlock) { if (op === ')') skipImportBlock = false; continue; }
    push(op, line);
  }
  return { toks, lines, consts, strings, nLines: line };
}

// index just past the closing backtick of a template literal whose body starts at i
function skipTemplate(src, i) {
  const n = src.length;
  while (i < n) {
    const ch = src[i];
    if (ch === '\\') { i += 2; continue; }
    if (ch === '`') return i + 1;
    if (ch === '$' && src[i + 1] === '{') { i = skipExpr(src, i + 2); continue; }
    i++;
  }
  return n;
}
// index just past the `}` closing a ${ … } expression
function skipExpr(src, i) {
  const n = src.length; let depth = 0;
  while (i < n) {
    const ch = src[i];
    if (ch === '`') { i = skipTemplate(src, i + 1); continue; }
    if (ch === '"' || ch === "'") { const q = ch; i++; while (i < n && src[i] !== q && src[i] !== '\n') { if (src[i] === '\\') i++; i++; } i++; continue; }
    if (ch === '{') depth++;
    else if (ch === '}') { if (depth === 0) return i + 1; depth--; }
    i++;
  }
  return n;
}

/**
 * Normalise a raw token list (from lex) into the common vocabulary.
 * returns { norm: string[], nlines: Int32Array }
 */
export function normalise(toks, lines) {
  const out = []; const outL = [];
  const N = toks.length;
  for (let k = 0; k < N; k++) {
    let t = toks[k]; const ln = lines[k];
    if (t === '(' || t === ')' || t === '{' || t === '}' || t === ';' || t === ':' || t === '@' || t === '!!' || t === '=>' || t === '#' || t === '\\') continue;
    if (t[0] === '#' || t === 'S' || t === 'N?') { out.push(t); outL.push(ln); continue; }
    const c0 = t.charCodeAt(0);
    const isId = (c0 >= 65 && c0 <= 90) || (c0 >= 97 && c0 <= 122) || c0 === 95 || c0 === 36;
    if (isId) {
      // namespace prefix drop: Math.sin, std::sin, this.x
      const nx = toks[k + 1];
      if (NS_DROP.has(t) && (nx === '.' || nx === '::' || nx === '->')) { k++; continue; }
      if (t.endsWith('_cast') || t === 'static_cast') {   // drop C++ cast and its <type>
        if (toks[k + 1] === '<') { let d = 0; for (k = k + 1; k < N; k++) { if (toks[k] === '<') d++; else if (toks[k] === '>') { d--; if (d === 0) break; } else if (toks[k] === '>>') { d -= 2; if (d <= 0) break; } } }
        continue;
      }
      if (DROP_WORDS.has(t)) continue;
      if (MAP_WORDS.has(t)) { for (const p of MAP_WORDS.get(t).split(' ')) { out.push(p); outL.push(ln); } continue; }
      if (KEEP_WORDS.has(t)) { out.push(t); outL.push(ln); continue; }
      const m = canonMath(t);
      if (m && (toks[k + 1] === '(' )) { out.push('f:' + m); outL.push(ln); continue; }
      out.push('I'); outL.push(ln); continue;
    }
    // operators
    if (t === '.' || t === '->' || t === '::' || t === '?.') {
      const nx = toks[k + 1];
      if (CAST_METHODS.has(nx)) { k++; if (toks[k + 1] === '(' && toks[k + 2] === ')') k += 2; continue; }
      // member access collapses: d.baudRate (Go receiver) == this.baudRate == baudRate == obj->a.b → one I.
      // A method call keeps its name class: x.sin( stays f:sin.
      const last = out.length ? out[out.length - 1] : '';
      if ((last === 'I' || last === ']') && nx && /^[A-Za-z_$]/.test(nx)) {
        const m = canonMath(nx);
        if (m && toks[k + 2] === '(') { out[out.length - 1] = 'f:' + m; k++; continue; }
        if (last === ']') { /* a[i].x → keep a[i] */ }
        k++; continue;
      }
      t = '.';
    }
    else if (t === '===') t = '==';
    else if (t === '!==') t = '!=';
    else if (t === ':=') t = '=';
    else if (t === '..<' || t === '..' || t === '...') t = '..';
    else if ((t === '+=' || t === '-=') && toks[k + 1] === '#1') { t = t === '+=' ? '++' : '--'; k++; }
    // drop empty <> and [] left behind by dropped type words
    if (t === '>' && out.length && out[out.length - 1] === '<') { out.pop(); outL.pop(); continue; }
    if (t === ']' && out.length && out[out.length - 1] === '[') { out.pop(); outL.pop(); continue; }
    // a[i] / a[3] → I: an array element and a scalar are the same thing to a port (ours keeps a per-bin
    // temporary where the upstream indexes its state array, or the other way round)
    if (t === ']' && out.length >= 3 && out[out.length - 3] === 'I' && out[out.length - 2] === '[' && (out[out.length - 1] === 'I' || out[out.length - 1][0] === '#')) {
      out.pop(); out.pop(); outL.pop(); outL.pop(); continue;
    }
    if (t === '*' || t === '&') {
      // C pointer/reference declarators after a dropped type: `float *x` → drop when the previous kept token
      // is not a value (an identifier, number, string, `)` or `]`)
      const p = out.length ? out[out.length - 1] : '';
      if (!(p === 'I' || p === 'S' || p === ']' || p[0] === '#' || p.startsWith('f:'))) continue;
    }
    out.push(t); outL.push(ln);
  }
  return { norm: out, nlines: Int32Array.from(outL) };
}

// 32-bit FNV-1a of a token string
export function tokHash(s) {
  let h = 0x811c9dc5;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 0x01000193); }
  return h >>> 0;
}

/**
 * Winnowing fingerprints over k-grams of normalised tokens.
 * returns arrays: hash, pos (token index of k-gram start), line (start), eline (end), table (1 if numeric-heavy)
 */
export function winnow(norm, nlines, k, w) {
  const N = norm.length;
  const res = { hash: [], pos: [], line: [], eline: [], table: [] };
  if (N < k) return res;
  const th = new Uint32Array(N); const isNum = new Uint8Array(N);
  for (let i = 0; i < N; i++) { th[i] = tokHash(norm[i]); const t = norm[i]; isNum[i] = (t[0] === '#' || t === ',' || t === 'S') ? 1 : 0; }
  const B = 0x9E3779B1 | 0;
  let Bk = 1; for (let i = 0; i < k - 1; i++) Bk = Math.imul(Bk, B);
  const G = N - k + 1; const gh = new Uint32Array(G);
  let h = 0; for (let i = 0; i < k; i++) h = (Math.imul(h, B) + th[i]) | 0;
  gh[0] = h >>> 0;
  for (let i = 1; i < G; i++) { h = (h - Math.imul(th[i - 1], Bk)) | 0; h = (Math.imul(h, B) + th[i + k - 1]) | 0; gh[i] = h >>> 0; }
  // numeric density prefix sum
  const pre = new Int32Array(N + 1); for (let i = 0; i < N; i++) pre[i + 1] = pre[i] + isNum[i];
  // low-information k-grams (argument / initialiser lists: `I , I , S , I …`) are never fingerprints:
  // fewer than 5 distinct tokens, or > 75 % of the k-gram is I / S / , / .
  // (`case 3 return S` repeated — a label/string switch — is just as empty)
  const LOWT = new Set(['I', 'S', ',', '.', '[', ']', 'case', 'return', 'break', 'default']);
  for (let v = 0; v <= 64; v++) LOWT.add('#' + v);
  const low = new Uint8Array(N); for (let i = 0; i < N; i++) low[i] = (LOWT.has(norm[i]) || (i > 0 && norm[i - 1] === 'case')) ? 1 : 0;
  const preLow = new Int32Array(N + 1); for (let i = 0; i < N; i++) preLow[i + 1] = preLow[i] + low[i];
  for (let i = 0; i < G; i++) {
    if ((preLow[i + k] - preLow[i]) * 4 > k * 3) { gh[i] = 0xFFFFFFFF; continue; }
    const d = new Set(); for (let j = i; j < i + k && d.size < 5; j++) d.add(th[j]);
    if (d.size < 5) gh[i] = 0xFFFFFFFF;
  }
  // winnowing: in each window of w consecutive k-gram hashes, pick the minimum (rightmost on ties); record once
  let lastPick = -1;
  const W = Math.min(w, G);
  for (let s = 0; s + W <= G; s++) {
    let mi = s; for (let j = s + 1; j < s + W; j++) if (gh[j] <= gh[mi]) mi = j;
    if (mi !== lastPick && gh[mi] !== 0xFFFFFFFF) {
      lastPick = mi;
      res.hash.push(gh[mi]); res.pos.push(mi); res.line.push(nlines[mi]); res.eline.push(nlines[mi + k - 1]);
      res.table.push((pre[mi + k] - pre[mi]) * 10 >= k * 6 ? 1 : 0);
    }
  }
  return res;
}

// output keys / field names: snake_case string literals (rtl_433's "boiler_modulation_level" etc.)
export function isKeyString(s) { return s.length >= 8 && s.length <= 48 && /^[a-z][a-z0-9]*(_[a-z0-9]+)+$/i.test(s); }

// colour palettes: a run of ≥ 64 "#rrggbb" in a JSON/source file, or one long hex string of rrggbb triples
export function paletteFromJson(src) {
  const m = src.match(/#[0-9a-fA-F]{6}\b/g); return m && m.length >= 64 ? m.map((x) => x.slice(1).toLowerCase()) : null;
}
export function paletteFromHex(s) {
  if (s.length < 64 * 6 || s.length % 6 || !/^[0-9a-fA-F]+$/.test(s)) return null;
  const o = []; for (let i = 0; i < s.length; i += 6) o.push(s.slice(i, i + 6).toLowerCase()); return o;
}
// fraction of entries (resampled to 256) within ±2 per channel
export function paletteSimilarity(a, b) {
  const at = (p, i) => p[Math.min(p.length - 1, Math.round(i * (p.length - 1) / 255))];
  let ok = 0, informative = 0;
  for (let i = 0; i < 256; i++) {
    const x = at(a, i), y = at(b, i);
    if (x === '000000' && y === '000000') continue;
    informative++;
    let good = true; for (let c = 0; c < 6; c += 2) if (Math.abs(parseInt(x.slice(c, c + 2), 16) - parseInt(y.slice(c, c + 2), 16)) > 2) good = false;
    if (good) ok++;
  }
  return informative >= 32 ? ok / informative : 0;
}
