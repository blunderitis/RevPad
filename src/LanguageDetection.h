#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include "ScintillaTypes.h"
#include "ScintillaCall.h"

namespace LanguageDetection
{
// Read the decoded editor buffer, including unsaved edits. Even a single line can be huge.
inline std::string sample(Scintilla::ScintillaCall& editor)
{
    constexpr Scintilla::Position limit = 8 * 1024;
    auto text = editor.StringOfRange({0, (std::min)(editor.Length(), limit)});
    if (text.find('\0') != text.npos) return {};
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    return text;
}

inline std::string_view firstLine(std::string_view text)
{
    return text.substr(0, text.find_first_of("\r\n"));
}

inline std::string_view skipSpace(std::string_view text)
{
    auto pos = text.find_first_not_of(" \t\r\n");
    return pos == text.npos ? std::string_view{} : text.substr(pos);
}

inline std::string_view takeWord(std::string_view& text)
{
    auto word = text.substr(0, text.find_first_of(" \t\r\n"));
    text = skipSpace(text.substr(word.size()));
    return word;
}

inline std::string_view interpreter(std::string_view command)
{
    command = skipSpace(command);
    auto name = takeWord(command);
    name.remove_prefix(name.find_last_of('/') + 1);
    if (name == "env")
    {
        // env can have options (notably -S) and variable assignments before the interpreter.
        do name = takeWord(command);
        while (!name.empty() && (name.front() == '-' || name.find('=') != name.npos));
        name.remove_prefix(name.find_last_of('/') + 1);
    }
    if (name == "scheme" || name == "scheme-script" || name == "chezscheme" || name == "guile" ||
        name == "gosh" || name == "gsi" || name == "csi" || name == "chibi-scheme" ||
        name == "racket" || name == "r6rs" || name == "r7rs")
        return "Scheme";
    if (name == "sh" || name == "bash" || name == "dash" || name == "ksh" || name == "zsh") return "Bash";
    constexpr std::string_view python = "python";
    if (name.starts_with(python) && name.find_first_not_of("0123456789.", python.size()) == name.npos) return "Python";
    if (name == "node" || name == "nodejs" || name == "zx" || name == "deno" || name == "bun") return "JavaScript";
    if (name == "ruby") return "Ruby";
    if (name == "perl") return "Perl";
    if (name == "lua") return "Lua";
    if (name == "php") return "PHP";
    if (name == "groovy") return "Java";
    return {};
}

inline std::string_view fromFirstLine(std::string_view line)
{
    if (line.find("*- C++ -*") != line.npos) return "C/C++";
    if (line.starts_with("#!")) return interpreter(line.substr(2));
    if (line.starts_with("<?xml")) return "Xml";
    if (line.starts_with("<?php")) return "PHP";
    if (line.starts_with("<html>") || line.starts_with("<!DOCTYPE html>") || line.starts_with("<!doctype html>"))
        return "Html";
    return {};
}

inline bool schemeForm(std::string_view line)
{
    if (!line.starts_with('(')) return false;
    line = skipSpace(line.substr(1));
    auto form = line.substr(0, line.find_first_of(" \t()"));
    return form == "define" || form == "define-library" || form == "define-module" ||
           form == "define-syntax" || form == "define-record-type" || form == "define-values" ||
           form == "syntax-rules" || form == "case-lambda" || form == "call/cc" ||
           form == "display" || form == "displayln" || form == "set!" || form == "lambda" ||
           ((form == "import" || form == "library") && skipSpace(line.substr(form.size())).starts_with('('));
}

inline std::string_view directiveLanguage(std::string_view directive)
{
    constexpr std::string_view include = "include";
    if (directive.starts_with(include))
    {
        auto path = skipSpace(directive.substr(include.size()));
        if (path.starts_with('<') || path.starts_with('"')) return "C/C++";
    }
    auto key = takeWord(directive);
    if (key == "pragma" && takeWord(directive) == "once") return "C/C++";
    if (key == "lang")
    {
        auto lang = takeWord(directive);
        if (lang == "scheme" || lang == "scheme/base" || lang == "racket" || lang == "racket/base" ||
            lang == "r5rs" || lang == "r6rs" || lang == "r7rs")
            return "Scheme";
    }
    if (key.starts_with("[derive(") || key.starts_with("![allow(")) return "Rust";
    return {};
}

// Only inspect unknown files. Look for code at the start of a line, skipping
// blank lines and leading comments such as license headers.
inline std::string_view fromSource(std::string_view source)
{
    bool goPackage = false;
    while (!source.empty())
    {
        source = skipSpace(source);
        if (source.empty()) break;
        if (source.starts_with("/*") || source.starts_with("#|"))
        {
            auto end = source.find(source.front() == '/' ? "*/" : "|#", 2);
            if (end == source.npos) break;
            source.remove_prefix(end + 2);
            continue;
        }
        auto line = firstLine(source);
        source.remove_prefix(line.size());
        if (line.starts_with("//") || line.starts_with(';')) continue;
        if (line.starts_with("```") || line.starts_with("~~~")) break;
        if (schemeForm(line)) return "Scheme";
        if (line.starts_with('#'))
        {
            if (auto lang = directiveLanguage(skipSpace(line.substr(1))); !lang.empty()) return lang;
            continue;
        }
        auto rest = line;
        auto word = takeWord(rest);
        if (word == "package")
        {
            auto name = takeWord(rest);
            goPackage = !name.empty() && name.find_first_of(".;") == name.npos && (rest.empty() || rest.starts_with("//"));
            if (goPackage && name == "main") return "Go";
            continue;
        }
        if (goPackage && (word == "import" || word == "var" || word == "const" || word == "type")) return "Go";
        if (word == "func" && rest.find('(') != rest.npos) return "Go";
        if (word == "type" && (rest.find(" struct {") != rest.npos || rest.find(" interface {") != rest.npos)) return "Go";

        if (word == "pub" || word.starts_with("pub("))
        {
            word = takeWord(rest);
            if (word == "struct" || word == "enum" || word == "trait" || word == "mod") return "Rust";
        }
        if (word == "async") word = takeWord(rest);
        if (word == "def")
        {
            auto close = rest.find(')');
            if (close == rest.npos || rest.find('(') >= close) continue;
            auto tail = skipSpace(rest.substr(close + 1));
            if (tail.starts_with(':') || (tail.starts_with("->") && tail.find(':') != tail.npos)) return "Python";
        }
        if (word == "from" && rest.find(" import ") != rest.npos) return "Python";

        if (word == "unsafe") word = takeWord(rest);
        if ((word == "fn" && rest.find('(') != rest.npos) || word.starts_with("println!(") ||
            (word == "use" && rest.find("::") != rest.npos) || (word == "let" && rest.starts_with("mut ")))
            return "Rust";
        if (line.starts_with("std::") || line.starts_with("using namespace ") || line.starts_with("template<") ||
            (word == "namespace" && rest.find('{') != rest.npos) ||
            line.starts_with("template <") || line.starts_with("typedef struct ") || line.starts_with("extern \"C\""))
            return "C/C++";
        if (word == "static") word = takeWord(rest);
        if (word == "inline") word = takeWord(rest);
        if ((word == "int" || word == "void" || word == "double" || word == "float" || word == "char" ||
             word == "bool" || word == "auto") && rest.find('(') != rest.npos)
            return "C/C++";
    }
    return {};
}
}
