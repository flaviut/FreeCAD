# SPDX-License-Identifier: LGPL-2.1-or-later
# /// script
# requires-python = ">=3.10"
# dependencies = ["tinycss2==1.5.1", "tree-sitter==0.25.2", "tree-sitter-cpp==0.23.4"]
# ///

import argparse
import ast
from html.parser import HTMLParser
from pathlib import Path
import subprocess
from xml.parsers import expat

import tinycss2
from tree_sitter import Language, Parser
import tree_sitter_cpp

CPP = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
FAMILY_APIS = {"QFont", "setFamily", "setFamilies", "setFontFamily", "setFontFamilies"}
MARKUP = {".svg", ".ui", ".ts", ".qss"}
BROWSER_MARKUP = {
    "src/Ext/freecad/freecad_doc.py",
    "src/Gui/OnlineDocumentation.cpp",
    "src/Mod/CAM/Path/Main/Sanity/HTMLTemplate.py",
}
EDITABLE_SVG = (
    "src/Gui/DAGView/DAGViewerDesign.svg",
    "src/Gui/Stylesheets/images_classic/icons classic.svg",
    "src/Mod/CAM/Tools/Shape/svg_source/",
    "src/Mod/TechDraw/Symbols/",
    "src/Mod/TechDraw/Templates/",
    "src/Mod/TechDraw/TDTest/",
)
STRING_WRAPPERS = {
    "QString",
    "QStringList",
    "QStringLiteral",
    "QLatin1String",
    "QLatin1StringView",
    "fromUtf8",
    "fromLatin1",
}
CSS_DEFAULTS = {"inherit", "initial", "revert", "revert-layer", "unset"}
CPP_PARSER = Parser(Language(tree_sitter_cpp.language()))
INHERIT = "Inherit the theme font or use QFontDatabase.systemFont()."
OUTLINE = "Outline the text so the artwork does not depend on installed fonts."


def css_families(rules):
    for rule in rules:
        if rule.type in {"qualified-rule", "at-rule"} and rule.content is not None:
            yield from css_families(tinycss2.parse_blocks_contents(rule.content))
        if rule.type != "declaration" or rule.lower_name not in {"font-family", "font"}:
            continue

        tokens = [token for token in rule.value if token.type not in {"whitespace", "comment"}]
        if not tokens or (
            len(tokens) == 1 and getattr(tokens[0], "lower_value", None) in CSS_DEFAULTS
        ):
            continue
        # Qt font shorthand also accepts size/weight without a family.
        if rule.lower_name == "font" and tokens[-1].type in {"dimension", "percentage", "number"}:
            continue
        yield rule.source_line


class RichText(HTMLParser):
    def __init__(self):
        super().__init__()
        self.font_lines = []
        self.in_style = False

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        line, _ = self.getpos()
        if tag == "font" and attrs.get("face"):
            self.font_lines.append(line)
        if style := attrs.get("style"):
            self.font_lines.extend(
                line - 1 + n for n in css_families(tinycss2.parse_blocks_contents(style))
            )
        if tag == "style":
            self.in_style = True

    def handle_endtag(self, tag):
        if tag == "style":
            self.in_style = False

    def handle_data(self, data):
        if self.in_style:
            line, _ = self.getpos()
            self.font_lines.extend(
                line - 1 + n for n in css_families(tinycss2.parse_stylesheet(data))
            )


def rich_families(text):
    if "<" not in text:
        return []
    parser = RichText()
    parser.feed(text)
    parser.close()
    return parser.font_lines


def xml_fonts(suffix, data):
    parser = expat.ParserCreate(namespace_separator="}")
    stack = []
    issues = []

    def start(tag, attrs):
        tag = tag.rsplit("}", 1)[-1]
        line = parser.CurrentLineNumber
        parent = stack[-1][:2] if stack else None
        if suffix == ".svg" and tag in {"text", "textPath", "flowRoot"}:
            issues.append((line, OUTLINE))
        if tag == "family" and parent == ("font", None):
            issues.append((line, INHERIT))
        style = tag == "string" and parent == ("property", "styleSheet")
        rich = tag in {"string", "source", "translation", "numerusform"}
        chunks = [] if rich else None
        stack.append((tag, attrs.get("name"), line, style, chunks))

    def chars(text):
        if stack and (chunks := stack[-1][-1]) is not None:
            chunks.append(text)

    def end(_tag):
        _, _, line, style, chunks = stack.pop()
        if not chunks:
            return
        text = "".join(chunks)
        lines = css_families(tinycss2.parse_stylesheet(text)) if style else rich_families(text)
        issues.extend((line - 1 + n, INHERIT) for n in lines)

    parser.StartElementHandler = start
    parser.CharacterDataHandler = chars
    parser.EndElementHandler = end
    parser.Parse(data, True)
    return issues


def resource_fonts(suffix, data):
    if suffix in {".svg", ".ui", ".ts"}:
        return xml_fonts(suffix, data)
    rules = tinycss2.parse_stylesheet(data.decode("utf-8"))
    return [(line, INHERIT) for line in css_families(rules)]


def py_name(node):
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        return node.attr
    return ""


def py_families(node):
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        yield node.value
    elif isinstance(node, (ast.Tuple, ast.List)):
        for item in node.elts:
            yield from py_families(item)
    elif isinstance(node, ast.IfExp):
        yield from py_families(node.body)
        yield from py_families(node.orelse)
    elif isinstance(node, ast.Call) and py_name(node.func) in {"GetString", "GetASCII"}:
        for default in node.args[1:2]:
            yield from py_families(default)


def python_fonts(data):
    for node in ast.walk(ast.parse(data)):
        if isinstance(node, ast.Call):
            name = py_name(node.func)
            if name in FAMILY_APIS:
                family = (
                    node.args[0]
                    if node.args
                    else next(
                        (kw.value for kw in node.keywords if kw.arg in {"family", "families"}), None
                    )
                )
                if any(py_families(family)):
                    yield node.lineno, INHERIT
            if name == "setStyleSheet" and node.args:
                for style in py_families(node.args[0]):
                    if any(css_families(tinycss2.parse_stylesheet(style))):
                        yield node.lineno, INHERIT
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            for line in rich_families(node.value):
                yield node.lineno + line - 1, INHERIT


def cpp_name(node):
    while node is not None:
        child = node.child_by_field_name("field") or node.child_by_field_name("name")
        if child is None:
            return node.text.decode("utf-8", errors="replace")
        node = child
    return ""


def cpp_args(node):
    if node is None:
        return []
    return [child for child in node.named_children if not child.is_extra]


def cpp_string(node):
    if node.type == "string_literal":
        return (
            b"".join(c.text for c in node.named_children)
            .decode("utf-8", errors="replace")
            .replace(r"\"", '"')
        )
    if node.type == "raw_string_literal":
        return next(
            c.text.decode("utf-8", errors="replace")
            for c in node.named_children
            if c.type == "raw_string_content"
        )
    if node.type in {"concatenated_string", "user_defined_literal"}:
        return "".join(cpp_string(c) for c in node.named_children)
    return ""


def cpp_families(node):
    if value := cpp_string(node):
        yield value
    if node.type in {
        "initializer_list",
        "argument_list",
        "binary_expression",
        "conditional_expression",
    }:
        for child in cpp_args(node):
            yield from cpp_families(child)
    if node.type == "call_expression":
        name = cpp_name(node.child_by_field_name("function"))
        args = cpp_args(node.child_by_field_name("arguments"))
        if name in {"GetASCII", "GetString"}:
            args = args[1:2]
        elif name not in STRING_WRAPPERS:
            return
        for arg in args:
            yield from cpp_families(arg)
    if node.type == "compound_literal_expression":
        if cpp_name(node.child_by_field_name("type")) in STRING_WRAPPERS:
            yield from cpp_families(node.child_by_field_name("value"))


def cpp_fonts(data):
    stack = [CPP_PARSER.parse(data).root_node]
    while stack:
        node = stack.pop()
        stack.extend(reversed(node.named_children))
        line = node.start_point.row + 1
        args = []
        if node.type == "call_expression":
            name = cpp_name(node.child_by_field_name("function"))
            args = cpp_args(node.child_by_field_name("arguments"))
            if name == "setStyleSheet" and args:
                for style in cpp_families(args[0]):
                    if any(css_families(tinycss2.parse_stylesheet(style))):
                        yield line, INHERIT
            if name not in FAMILY_APIS:
                continue
        elif (
            node.type == "init_declarator"
            and cpp_name(node.parent.child_by_field_name("type")) == "QFont"
        ):
            value = node.child_by_field_name("value")
            if value is not None and value.type in {"argument_list", "initializer_list"}:
                args = cpp_args(value)
        elif (
            node.type == "compound_literal_expression"
            and cpp_name(node.child_by_field_name("type")) == "QFont"
        ):
            args = cpp_args(node.child_by_field_name("value"))
        elif node.parent is not None and node.parent.type not in {
            "concatenated_string",
            "user_defined_literal",
        }:
            for offset in rich_families(cpp_string(node)):
                yield line + offset - 1, INHERIT
        if args and any(cpp_families(args[0])):
            yield line, INHERIT


def scan(path):
    if path.parts[:1] != ("src",) or path.parts[1:2] in {("3rdParty",), ("Doc",)}:
        return ()
    # Drawing templates and design sources need editable text.
    if path.as_posix().startswith(EDITABLE_SVG):
        return ()
    if path.as_posix() in BROWSER_MARKUP:
        return ()
    # Crowdin owns locale-suffixed catalogs; lint only source catalogs.
    if path.suffix == ".ts" and "_" in path.stem:
        return ()
    if path.suffix in MARKUP:
        data = path.read_bytes()
        if path.suffix == ".ts" and b"&lt;" not in data:
            return ()
        return resource_fonts(path.suffix, data)
    if path.suffix in CPP | {".py"}:
        data = path.read_bytes()
        # Skip translation units with no font API or embedded markup.
        if any(
            token in data
            for token in (
                b"QFont",
                b"setFamily",
                b"setFamilies",
                b"setFontFamil",
                b"setStyleSheet",
                b"font-family",
                b"<font",
                b"<style",
            )
        ):
            return python_fonts(data) if path.suffix == ".py" else cpp_fonts(data)
    return ()


def main():
    parser = argparse.ArgumentParser(description="Check UI fonts and static SVG text.")
    parser.add_argument(
        "paths", nargs="*", type=Path, help="Check paths instead of all tracked sources"
    )
    args = parser.parse_args()
    paths = args.paths
    if not paths:
        tracked = subprocess.check_output(["git", "ls-files", "-z", "--", "src/"])
        paths = [Path(name) for name in tracked.decode().split("\0") if name]
    failed = False
    for path in paths:
        for line, message in sorted(set(scan(path))):
            print(f"{path}:{line}: {message}")
            failed = True
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
