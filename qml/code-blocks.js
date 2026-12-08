// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library
.import "markup.js" as Markup

// A message's code (the author's spec, 12-05). TimelineModel puts a code
// block between its own two marks (kCodeOpen, kCodeClose: tags it never
// makes from the text) with the code escaped and nothing else in it, and
// inline code as a bare <code>; MessageText.qml draws the parts.

var open = "<rustrx-code>"
var close = "</rustrx-code>"
// right after open, where the block names its language: one of the names
// in langs below (TimelineModel::codeLanguage maps what was sent)
var langOpen = "<rustrx-lang>"
var langClose = "</rustrx-lang>"

// whether the text holds a code block (MessageText draws it; the message's
// one Label draws the rest, inline code as RichText)
function marked(html) {
    return String(html || "").indexOf(open) >= 0
}

// the code as it was sent, from its escaped form ("&amp;" last, so an
// escaped "&lt;" in the code stays as typed)
function unescaped(s) {
    return String(s).replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, "\"")
                    .replace(/&apos;/g, "'").replace(/&nbsp;/g, " ").replace(/&amp;/g, "&")
}

// whether a text part draws nothing (white space and tags around it, as
// between </p> and a block): left out, so no empty line shows
function blank(styled) {
    return styled.indexOf("<img") < 0 && styled.replace(/<[^>]*>/g, "").replace(/&nbsp;/g, " ").trim().length === 0
}

// a text part without the paragraph's open at its start and close at its
// end (and the white space there): a block starts on its own line anyway,
// and StyledText would draw each of them as an empty line beside the box
function trimmed(styled) {
    return styled.replace(/^\s+/, "").replace(/^<p>/, "").replace(/\s+$/, "").replace(/<\/p>$/, "")
}

// [{ code, text }]: a code part's text plain, a text part's as marked up
// (trimmed when there is a block)
function parts(html) {
    var s = String(html || ""), out = [], at = 0
    while (at < s.length) {
        var i = s.indexOf(open, at)
        if (i < 0) break
        var j = s.indexOf(close, i + open.length)
        if (j < 0) break
        var before = s.slice(at, i)
        if (!blank(before)) out.push({ code: false, text: trimmed(before) })
        var inner = s.slice(i + open.length, j), lang = ""
        if (inner.indexOf(langOpen) === 0) {
            var k = inner.indexOf(langClose)
            if (k > 0) {
                lang = inner.slice(langOpen.length, k)
                inner = inner.slice(k + langClose.length)
            }
        }
        var part = { code: true, text: unescaped(inner) }
        if (lang.length) part.lang = lang
        out.push(part)
        at = j + close.length
    }
    var rest = s.slice(at)
    if (!blank(rest)) out.push({ code: false, text: at > 0 ? trimmed(rest) : rest })
    return out
}

// whether a text (part) needs RichText: StyledText draws no background
function rich(text) {
    return String(text || "").indexOf("<code>") >= 0
}

// a text part with inline code as RichText: the code in its box colours
// and font, a space of the code's on each side; links in the link colour
// (RichText draws them blue, linkColor is StyledText's) and paragraphs
// without RichText's margins, so it reads as the StyledText rows do.
// look: { link, background, colour, font, size } (colours as "#rrggbb")
function richText(text, look) {
    var span = "<span style=\"background-color:" + look.background + ";color:" + look.colour
               + ";font-family:'" + look.font + "';font-size:" + look.size + "px\">&nbsp;"
    return text.replace(/<code>/g, span).replace(/<\/code>/g, "&nbsp;</span>")
               .split("<a href=\"").join("<a style=\"color:" + look.link + "\" href=\"")
               .replace(/<(p|h[1-6])>/g, "<$1 style=\"margin-top:0;margin-bottom:0\">")
}

// ---- syntax colours (0.9.3, B2) ----
// A small highlighter: keywords, strings, comments and numbers, by the
// block's language (its fence's or class's), else by a careful guess,
// else none. The result is StyledText: the code escaped, its spaces,
// indents and lines kept as PlainText draws them (StyledText folds runs
// of spaces and new lines: "&nbsp;" and "<br>" instead), each coloured
// run in a <font color> with a colour of the palette only.

// longer code stays white: the colours are not worth the time (on the
// C2, Qt 5.6 interprets this at about 13 ms per 1000 characters, once per
// block: up to about 30 ms for 2000, measured 12-08)
var maxHighlight = 2000

// a word list, split at spaces or commas (a comma after "let": the ES5
// check in tests/ reads "let" and a space as code)
function words(list) {
    var o = {}
    var a = list.split(/[ ,]/)
    for (var i = 0; i < a.length; i++) o[a[i]] = true
    return o
}

var cLike = "if else for while do switch case default break continue return goto sizeof typedef struct union enum static const extern volatile register inline void char short int long float double signed unsigned bool true false NULL"
// line: line comment starts; block: [open, close]; quotes: string quotes;
// hash: "#" starts a comment only at a line's start or after a space;
// nocase: keywords in any case (SQL)
var langs = {
    rust: { line: ["//"], block: ["/*", "*/"], quotes: "\"", charQuote: true,
            kw: words("as async await break const continue crate dyn else enum extern false fn for if impl in let,loop match mod move mut pub ref return self Self static struct super trait true type unsafe use where while Box Option Result Some None Ok Err String Vec u8 u16 u32 u64 u128 usize i8 i16 i32 i64 i128 isize f32 f64 bool char str") },
    c: { line: ["//"], block: ["/*", "*/"], quotes: "\"'", kw: words(cLike + " #include #define #if #ifdef #ifndef #endif #else #pragma") },
    cpp: { line: ["//"], block: ["/*", "*/"], quotes: "\"'",
           kw: words(cLike + " class public private protected virtual override final new delete this namespace using template typename auto nullptr constexpr noexcept explicit friend operator try catch throw mutable decltype static_cast const_cast reinterpret_cast dynamic_cast #include #define #if #ifdef #ifndef #endif #else #pragma emit signals slots") },
    python: { line: ["#"], quotes: "\"'", triple: true,
              kw: words("and as assert async await break class continue def del elif else except False finally for from global if import in is lambda None nonlocal not or pass raise return True try while with yield self") },
    js: { line: ["//"], block: ["/*", "*/"], quotes: "\"'`",
          kw: words("async await break case catch class const continue debugger default delete do else export extends false finally for function if import in instanceof let,new null of return super switch this throw true try typeof undefined var void while with yield") },
    ts: { line: ["//"], block: ["/*", "*/"], quotes: "\"'`",
          kw: words("async await break case catch class const continue default delete do else enum export extends false finally for function if implements import in instanceof interface let,new null of private protected public readonly return static super switch this throw true try type typeof undefined var void while yield any boolean number string never unknown") },
    qml: { line: ["//"], block: ["/*", "*/"], quotes: "\"'`",
           kw: words("import as property readonly alias signal function var let,const if else for while return true false null undefined parent id default required on") },
    java: { line: ["//"], block: ["/*", "*/"], quotes: "\"'",
            kw: words("abstract boolean break byte case catch char class const continue default do double else enum extends final finally float for if implements import instanceof int interface long native new null package private protected public return short static super switch synchronized this throw throws try true false var void volatile while") },
    kotlin: { line: ["//"], block: ["/*", "*/"], quotes: "\"'",
              kw: words("as break class continue do else false for fun if in interface is null object package return super this throw true try typealias val var when while by companion data enum import init override private protected public sealed suspend") },
    go: { line: ["//"], block: ["/*", "*/"], quotes: "\"'`",
          kw: words("break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var nil true false error string int bool byte") },
    csharp: { line: ["//"], block: ["/*", "*/"], quotes: "\"'",
              kw: words("abstract as async await base bool break byte case catch char class const continue decimal default do double else enum event false finally float for foreach if in int interface internal is long namespace new null object out override private protected public readonly ref return sealed static string struct switch this throw true try typeof using var virtual void while") },
    swift: { line: ["//"], block: ["/*", "*/"], quotes: "\"",
             kw: words("as break case class continue default defer do else enum extension false for func guard if import in init let,nil protocol return self static struct switch throw throws true try var where while") },
    sh: { line: ["#"], hash: true, quotes: "\"'",
          kw: words("if then else elif fi for while until do done case esac in function return local export readonly set unset shift exit echo source alias cd test") },
    json: { quotes: "\"", kw: words("true false null") },
    yaml: { line: ["#"], hash: true, quotes: "\"'", kw: words("true false null yes no on off") },
    toml: { line: ["#"], hash: true, quotes: "\"'", kw: words("true false") },
    sql: { line: ["--"], block: ["/*", "*/"], quotes: "'\"", nocase: true,
           kw: words("select from where and or not insert into values update set delete create table drop alter index join left right inner outer on as group by order having limit offset union all distinct null is in like between case when then else end primary key foreign references default begin commit rollback") },
    lua: { line: ["--"], quotes: "\"'",
           kw: words("and break do else elseif end false for function goto if in local nil not or repeat return then true until while") },
    ruby: { line: ["#"], quotes: "\"'",
            kw: words("alias and begin break case class def defined? do else elsif end ensure false for if in module next nil not or redo rescue retry return self super then true undef unless until when while yield require attr_accessor puts") },
    php: { line: ["//", "#"], block: ["/*", "*/"], quotes: "\"'",
           kw: words("abstract and array as break case catch class clone const continue declare default do echo else elseif empty extends final finally fn for foreach function global if implements include interface isset namespace new null or private protected public require return static switch throw trait true false try use var while") },
    css: { block: ["/*", "*/"], quotes: "\"'", kw: words("important") },
    nix: { line: ["#"], block: ["/*", "*/"], quotes: "\"", kw: words("let,in with rec inherit if then else import assert true false null") },
    xml: { block: ["<!--", "-->"], quotes: "\"'", tags: true, kw: {} },
    diff: { lines: true }
}

// a language for code that names none: only where the code says so
// plainly; "" otherwise
function guess(code) {
    var s = String(code || "")
    if (!s.length || s.length > maxHighlight) return ""
    var first = s.slice(0, 200)
    if (/^#!/.test(first)) {
        if (/python/.test(first.split("\n")[0])) return "python"
        if (/node/.test(first.split("\n")[0])) return "js"
        return "sh"
    }
    if (/^(diff --git |--- \S|@@ -\d)/m.test(s) && /^[+-]/m.test(s)) return "diff"
    if (/^\s*<\?xml|^\s*<!DOCTYPE/i.test(s)) return "xml"
    if (/^\s*#include\s*[<"]/m.test(s)) return "cpp"
    if (/^\s*import QtQuick/m.test(s)) return "qml"
    if (/\bfn\s+\w+\s*[<(]/.test(s) && /[{;]/.test(s)) return "rust"
    if (/^\s*(def|class)\s+\w+[^\n{;]*:\s*$/m.test(s)) return "python"
    if (/^\s*(function\s+\w+\s*\(|(const|let|var)\s+\w+\s*=)/m.test(s) && /[;{}]/.test(s)) return "js"
    if (/^\s*[\[{]/.test(s) && /[\]}]\s*$/.test(s)) {
        try { JSON.parse(s); return "json" } catch (e) {}
    }
    return ""
}

// the tokens of code in a language: [{ k, s }], k "" for plain text,
// else "keyword", "string", "comment", "number", "added", "removed"
function tokens(code, lang) {
    var L = langs[lang]
    var out = []
    if (!L) return [{ k: "", s: code }]
    if (L.lines) {
        // a diff: whole lines by their first character
        var lines = code.split("\n")
        for (var n = 0; n < lines.length; n++) {
            var ln = lines[n]
            var k = /^(\+\+\+|---)( |$)/.test(ln) ? "keyword"
                  : ln.charAt(0) === "+" ? "added" : ln.charAt(0) === "-" ? "removed"
                  : /^@@/.test(ln) ? "keyword" : ""
            push(out, k, ln + (n < lines.length - 1 ? "\n" : ""))
        }
        return out
    }
    var i = 0, n2 = code.length
    while (i < n2) {
        var c = code.charAt(i)
        var prev = i > 0 ? code.charAt(i - 1) : "\n"
        // a block comment
        if (L.block && code.substr(i, L.block[0].length) === L.block[0]) {
            var e = code.indexOf(L.block[1], i + L.block[0].length)
            e = e < 0 ? n2 : e + L.block[1].length
            push(out, "comment", code.slice(i, e)); i = e; continue
        }
        // a line comment
        var lc = lineComment(L, code, i, prev)
        if (lc) {
            var nl = code.indexOf("\n", i)
            nl = nl < 0 ? n2 : nl
            push(out, "comment", code.slice(i, nl)); i = nl; continue
        }
        // a tag's name (XML, HTML)
        if (L.tags && c === "<") {
            var t = /^<\/?[A-Za-z][\w:.-]*/.exec(code.slice(i, i + 64))
            if (t) { push(out, "keyword", t[0]); i += t[0].length; continue }
        }
        // a string; Python's triple quotes; Rust's 'c' only (a lifetime is no string)
        if (L.quotes && L.quotes.indexOf(c) >= 0) {
            var end = stringEnd(code, i, c, L.triple && code.substr(i, 3) === c + c + c)
            push(out, "string", code.slice(i, end)); i = end; continue
        }
        if (L.charQuote && c === "'") {
            var m = /^'(?:\\.[^'\n]{0,8}|[^\\'\n])'/.exec(code.slice(i, i + 14))
            if (m) { push(out, "string", m[0]); i += m[0].length; continue }
        }
        // a number, not inside a word
        if (/[0-9]/.test(c) && !/[\w.]/.test(prev)) {
            var num = /^(0[xX][0-9a-fA-F_]+|0[bB][01_]+|[0-9][0-9_]*(\.[0-9][0-9_]*)?([eE][+-]?[0-9]+)?)[a-zA-Z0-9_]*/.exec(code.slice(i, i + 64))
            push(out, "number", num[0]); i += num[0].length; continue
        }
        // a word: a keyword or plain ("#include" as one word in C)
        var w = wordAt(code, i)
        if (w && !/[\w$]/.test(prev) && (w.charAt(0) !== "#" || lang === "c" || lang === "cpp")) {
            var word = w
            var key = L.nocase ? word.toLowerCase() : word
            push(out, L.kw && L.kw.hasOwnProperty(key) ? "keyword" : "", word); i += word.length; continue
        }
        push(out, "", c); i++
    }
    return out
}

// the word that starts at i ("#" may open it, "?" may end Ruby's), or ""
function wordAt(code, i) {
    var c = code.charCodeAt(i), j = i
    if (c === 35) c = code.charCodeAt(++j)
    if (!(c === 95 || (c >= 65 && c <= 90) || (c >= 97 && c <= 122))) return ""
    j++
    while (j < code.length) {
        c = code.charCodeAt(j)
        if (c === 95 || c === 63 || (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122)) j++
        else break
    }
    return code.slice(i, j)
}

function lineComment(L, code, i, prev) {
    if (!L.line) return false
    for (var j = 0; j < L.line.length; j++) {
        var m = L.line[j]
        if (code.substr(i, m.length) !== m) continue
        // "#" in a shell word ("a#b", "$#") is none
        if (m === "#" && L.hash && !/\s/.test(prev)) continue
        return true
    }
    return false
}

// where a string that starts at i ends: after its closing quote (a "\"
// escapes), at the line's end for an unclosed one (backticks and triple
// quotes run over lines)
function stringEnd(code, i, q, triple) {
    var j = i + (triple ? 3 : 1)
    while (j < code.length) {
        var c = code.charAt(j)
        if (c === "\\") { j += 2; continue }
        if (triple ? code.substr(j, 3) === q + q + q : c === q) return j + (triple ? 3 : 1)
        if (c === "\n" && !triple && q !== "\x60") return j
        j++
    }
    return code.length
}

function push(out, k, s) {
    if (!s.length) return
    var last = out.length ? out[out.length - 1] : null
    if (last && last.k === k) last.s += s
    else out.push({ k: k, s: s })
}

// tokens as StyledText: each coloured run in its palette colour, the text
// escaped, tabs as spaces, a space that StyledText would fold (one at a
// line's start or after another) as "&nbsp;", a new line as "<br>"
function styled(toks, palette) {
    var out = "", atStart = true, afterSpace = false
    for (var t = 0; t < toks.length; t++) {
        var tk = toks[t], colour = tk.k ? palette[tk.k] : ""
        var raw = tk.s.indexOf("\t") >= 0 ? tk.s.replace(/\t/g, tabText) : tk.s
        // runs of spaces: the first stays a space unless it opens a line
        // or follows one, the others are "&nbsp;"
        var text = Markup.escaped(raw)
                      .replace(/(^|\n)?( +)/g, function (m, line, run, at) {
                          var first = line !== undefined && line !== "" || (at === 0 && (atStart || afterSpace))
                          return (line || "") + (first ? "&nbsp;" : " ") + nbsp(run.length - 1)
                      })
                      .replace(/\n/g, "<br>")
        var last = raw.charAt(raw.length - 1)
        if (raw.length) {
            atStart = last === "\n"
            afterSpace = last === " "
        }
        out += colour ? "<font color=\"" + colour + "\">" + text + "</font>" : text
    }
    return out
}

// a tab as four spaces (StyledText has no tab stops)
var tabText = "    "
function nbsp(n) {
    var s = ""
    for (var i = 0; i < n; i++) s += "&nbsp;"
    return s
}

// the code coloured as StyledText, or "" for none (no language known or
// guessed, too long): the box then draws it as PlainText, as before.
// Kept for the next delegate that shows the same code (scrolling back)
var cache = {}
var cacheKeys = []
var cacheMax = 48
function highlight(code, lang, palette) {
    var s = String(code || "")
    if (!s.length || s.length > maxHighlight) return ""
    var name = langs[lang] ? lang : guess(s)
    if (!name) return ""
    var key = name + "\n" + palette.keyword + palette.string + palette.comment + palette.number + "\n" + s
    if (cache.hasOwnProperty(key)) return cache[key]
    var out = styled(tokens(s, name), palette)
    cache[key] = out
    cacheKeys.push(key)
    if (cacheKeys.length > cacheMax) delete cache[cacheKeys.shift()]
    return out
}
