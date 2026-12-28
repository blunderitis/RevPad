"""Compile the Windows editor's language definitions into the GTK executable."""
import configparser
import json
import re
import sys
from pathlib import Path

config = configparser.RawConfigParser(strict=False, delimiters=("=",), allow_no_value=True)
config.optionxform = str
properties = Path(sys.argv[1])
for source in (properties, properties.with_name("LexerStyles1-67.ini"), properties.with_name("LexerStyles68Plus.ini")):
    config.read_string(source.read_text(encoding="utf-8-sig"))
tables = {}


def add(table, *fields):
    tables.setdefault(table, []).append(fields)


dark_theme = configparser.ConfigParser()
dark_theme.read(sys.argv[3], encoding="utf-8-sig")
substitutions = dark_theme["SubstColors"]


def packed(color):
    return int.from_bytes(bytes.fromhex(color), "little")


for name, value in config["variables"].items():
    add("languageVariables", name, value)

for source, replacement in substitutions.items():
    add("darkSubstitutions", packed(source), packed(replacement))


for key, table in [("language", "extensions"), ("filelanguage", "filenames")]:
    for language, patterns in config[key].items():
        for pattern in patterns.split(";"):
            if pattern.strip():
                add(table, pattern.strip().lower(), language)

for section, languages in config["lexers"].items():
    lexer = config.get(section, "LexerName", fallback="")
    if not lexer:
        continue
    add("lexerSections", lexer, section)
    add("lexerIds", section, config.get(section, "Lexer", fallback="0"))
    for language in languages.split(";"):
        add("lexers", language, lexer)
    for key, value in config[section].items():
        if key.startswith("Prop_"):
            add("properties", lexer, key[5:], value)
        match = re.fullmatch(r"Style(\d+)", key, re.I)
        if match:
            expanded = re.sub(r"\$\(([^)]+)\)", lambda m: config["variables"].get(m[1], ""), value)
            parts = expanded.split(";")
            foreground = parts[1] if len(parts) > 1 and re.fullmatch(r"[\da-fA-F]{6}", parts[1]) else "000000"
            background = parts[2] if len(parts) > 2 and re.fullmatch(r"[\da-fA-F]{6}", parts[2]) else "FFFFFF"
            if len(parts) > 6 and re.fullmatch(r"[\da-fA-F]{6}", parts[6]):
                background = parts[6]
            flags = int(parts[4]) if len(parts) > 4 and parts[4].isdigit() else 0
            add("styles", lexer, int(match[1]), packed(foreground), packed(background),
                flags, parts[0], parts[3] if len(parts) > 3 else "",
                int(parts[5]) if len(parts) > 5 and parts[5].isdigit() else 0,
                int(len(parts) > 7 and bool(parts[7])))

for section in config.sections():
    if section.startswith("lang_"):
        values = config[section]
        line = values.get("CommentLine", "").rstrip("~")
        begin = values.get("CommentStreamStart", "").rstrip("~")
        end = values.get("CommentStreamEnd", "").rstrip("~")
        if line or (begin and end):
            add("commentStyles", section[5:], line, begin, end, int(values.get("CommentLineAtStart", "0") == "1"))
        for key, value in values.items():
            if key.lower() == "functionregex" and value:
                add("functions", section[5:], value.rstrip("~"))
            if key.lower() == "functionregextrim" and value:
                add("functionTrim", section[5:], value.rstrip("~"))
            if key.lower() == "autocompletion" and value:
                add("completionWords", section[5:], value)
            match = re.fullmatch(r"Keywords(\d+)", key, re.I)
            if match and value:
                add("keywords", section[5:], int(match[1])-1, value)

snippets = configparser.RawConfigParser(strict=False, delimiters=("=",), allow_no_value=True)
snippets.optionxform = str
snippets.read_string(Path(sys.argv[2]).read_text(encoding="utf-8-sig"))
for section in snippets.sections():
    for key, value in snippets[section].items():
        if key.startswith("snippet_") and value:
            add("snippets", section, key[8:], value)

types = {"languageVariables": "Mapping", "functionTrim": "Mapping", "completionWords": "Mapping", "darkSubstitutions": "ColorPair", "lexerIds": "Mapping", "lexerSections": "Mapping", "functions": "Mapping", "extensions": "Mapping", "filenames": "Mapping", "lexers": "Mapping",
         "properties": "Property", "styles": "Style", "keywords": "IndexedValue", "commentStyles": "CommentEntry", "snippets": "Property"}
with Path(sys.argv[4]).open("w", encoding="utf-8") as output:
    for name, rows in tables.items():
        print(f"constexpr {types[name]} {name}[] = {{", file=output)
        for row in rows:
            print("    {" + ", ".join(json.dumps(field, ensure_ascii=False) for field in row) + "},", file=output)
        print("};", file=output)
