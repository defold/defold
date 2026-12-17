#!/usr/bin/env python
"""Aggregate Lua language-server annotations for the Defold API."""

import fnmatch
import html
import os
import re
import tempfile
from collections import defaultdict
from html.parser import HTMLParser
from pathlib import Path

import yaml

import script_doc_ddf_pb2


GENERATED_NOTICE = """--[[
Generated using the Defold build pipeline

./scripts/build.py build_docs
]]

---@meta
---@diagnostic disable: lowercase-global
---@diagnostic disable: missing-return
---@diagnostic disable: args-after-dots
"""

REFERENCE_BASE_URL = "https://defold.com/ref"

LUA_BUILTIN_TYPES = frozenset({
    "nil",
    "any",
    "boolean",
    "number",
    "integer",
    "string",
    "userdata",
    "function",
    "thread",
    "table",
    "file",
})

LUA_LITERAL_TYPES = frozenset({
    "false",
    "true",
})

ANNOTATION_CONTEXTS = frozenset({
    "all",
    "editor",
    "runtime",
})

CONTEXTUAL_METADATA_SECTIONS = frozenset({
    "aliases",
    "classes",
    "function_overloads",
    "generics",
})


def load_metadata(path):
    with open(path, encoding="utf-8") as metadata_file:
        metadata = yaml.safe_load(metadata_file)
    if not isinstance(metadata, dict):
        raise ValueError("Lua annotation metadata must be a mapping")
    return metadata


def _is_editor_document(source_path):
    return Path(source_path).name in {
        "editor.apidoc",
        "editor.apidoc.apidoc",
    }


def _documents_for_context(documents, context):
    if context not in ANNOTATION_CONTEXTS:
        raise ValueError("Unknown Lua annotation context: %s" % context)
    if context == "all":
        return documents
    include_editor = context == "editor"
    return [
        document
        for document in documents
        if _is_editor_document(document[0]) == include_editor
    ]


def _metadata_for_context(metadata, context):
    editor_only = metadata.get("editor_only_metadata", {})
    unknown_sections = set(editor_only) - CONTEXTUAL_METADATA_SECTIONS
    if unknown_sections:
        raise ValueError(
            "Unknown editor-only metadata section(s): %s"
            % ", ".join(sorted(unknown_sections)))
    for section, names in editor_only.items():
        unknown_names = set(names) - set(metadata.get(section, {}))
        if unknown_names:
            raise ValueError(
                "Unknown editor-only %s entries: %s"
                % (section, ", ".join(sorted(unknown_names))))

    if context == "all":
        return metadata

    result = dict(metadata)
    for section in CONTEXTUAL_METADATA_SECTIONS:
        values = metadata.get(section, {})
        editor_names = set(editor_only.get(section, []))
        if context == "editor":
            result[section] = {
                name: value
                for name, value in values.items()
                if name in editor_names
            }
        else:
            result[section] = {
                name: value
                for name, value in values.items()
                if name not in editor_names
            }
    return result


def write_if_changed(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.read_text(encoding="utf-8") == data:
        return False
    fd, temporary_name = tempfile.mkstemp(prefix=".%s." % path.name, dir=str(path.parent))
    temporary_path = Path(temporary_name)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as output:
            output.write(data)
        os.replace(str(temporary_path), str(path))
    finally:
        if temporary_path.exists():
            temporary_path.unlink()
    return True


class _LuaDocHtmlConverter(HTMLParser):
    BLOCK_TAGS = {"br", "div", "li", "p", "tr", "ul", "ol", "dl", "dt", "dd", "pre"}

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.parts = []
        self.link_targets = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag in self.BLOCK_TAGS:
            self.parts.append("\n")
        if tag == "li":
            self.parts.append("- ")
        elif tag in ("code", "tt"):
            self.parts.append("`")
        elif tag in ("strong", "b"):
            self.parts.append("**")
        elif tag in ("em", "i"):
            self.parts.append("*")
        elif tag == "a":
            self.parts.append("[")
            self.link_targets.append(attrs.get("href", ""))

    def handle_endtag(self, tag):
        if tag in ("code", "tt"):
            self.parts.append("`")
        elif tag in ("strong", "b"):
            self.parts.append("**")
        elif tag in ("em", "i"):
            self.parts.append("*")
        elif tag == "a":
            target = self.link_targets.pop() if self.link_targets else ""
            self.parts.append("](%s)" % target if target else "]")
        if tag in self.BLOCK_TAGS:
            self.parts.append("\n")

    def handle_data(self, data):
        self.parts.append(data)

    def text(self):
        value = "".join(self.parts)
        value = re.sub(r"[ \t]+\n", "\n", value)
        value = re.sub(r"\n[ \t]+", "\n", value)
        value = re.sub(r"\n{3,}", "\n\n", value)
        return value.strip()


def _protect_balanced_doc_tags(value):
    replacements = {}
    parts = []
    cursor = 0
    prefixes = ("[ref:", "[type:")
    opening_to_closing = {"[": "]", "{": "}", "(": ")", "<": ">"}
    closing = frozenset(opening_to_closing.values())

    while cursor < len(value):
        matches = [
            (value.find(prefix, cursor), prefix)
            for prefix in prefixes
        ]
        matches = [match for match in matches if match[0] >= 0]
        if not matches:
            parts.append(value[cursor:])
            break

        start, prefix = min(matches)
        stack = ["]"]
        quote = None
        escaped = False
        end = None
        for index in range(start + len(prefix), len(value)):
            char = value[index]
            if quote is not None:
                if escaped:
                    escaped = False
                elif char == "\\":
                    escaped = True
                elif char == quote:
                    quote = None
                continue
            if char in ("'", '"'):
                quote = char
            elif char in opening_to_closing:
                stack.append(opening_to_closing[char])
            elif char in closing:
                if char != stack[-1]:
                    break
                stack.pop()
                if not stack:
                    end = index
                    break

        parts.append(value[cursor:start])
        if end is None:
            parts.append(value[start:start + 1])
            cursor = start + 1
            continue

        token = "\ue000%d\ue001" % len(replacements)
        replacements[token] = "`%s`" % html.unescape(
            value[start + len(prefix):end])
        parts.append(token)
        cursor = end + 1

    return "".join(parts), replacements


def lua_doc_text(value):
    if not value:
        return ""
    value = re.sub(r"\[icon:.*?\]", "", value)
    value, replacements = _protect_balanced_doc_tags(value)
    converter = _LuaDocHtmlConverter()
    converter.feed(value)
    value = converter.text()
    for token, replacement in replacements.items():
        value = value.replace(token, replacement)
    value = re.sub(r"^\s*:\s*", "", value, flags=re.MULTILINE)
    return value


def lua_doc_lines(value):
    value = lua_doc_text(value)
    if not value:
        return []
    return ["---%s" % line if line else "---" for line in value.splitlines()]


def _lua_doc_example_text(value):
    return re.sub(
        r"\[icon:([\w| ]+)\]",
        lambda match: '<span class="icon-%s"></span>' % match.group(1).lower(),
        value,
        flags=re.IGNORECASE)


def _reference_url(namespace, element):
    if namespace is None:
        return None
    anchor = element.name
    if element.type == script_doc_ddf_pb2.FUNCTION:
        anchor += ":%s" % "-".join(
            parameter.name for parameter in element.parameters)
    anchor = re.sub(r'["#*]', "", anchor)
    return "%s/%s-lua#%s" % (REFERENCE_BASE_URL, namespace, anchor)


def _append_reference_link(lines, reference_url):
    if reference_url:
        if lines:
            lines.append("---")
        lines.append("---[Open in Browser](%s)" % reference_url)


def _element_doc_lines(element, related_elements=(), reference_url=None):
    lines = lua_doc_lines(element.description or element.brief)
    examples = []
    for documented_element in (element, *related_elements):
        example = documented_element.examples
        if example and example not in examples:
            examples.append(example)
    if examples:
        if lines:
            lines.append("---")
        lines.extend(["---**Examples:**", "---"])
        for index, example in enumerate(examples):
            if index:
                lines.append("---")
            lines.extend(
                "---%s" % line if line else "---"
                for line in _lua_doc_example_text(example).splitlines())
    _append_reference_link(lines, reference_url)
    return lines


def _replace_type_identifier(expression, source, target):
    pattern = r"(?<![\w.])%s(?![\w.]|\s*:)" % re.escape(source)
    return re.sub(pattern, target, expression)


def _normalize_legacy_function_type(expression):
    match = re.match(r"^function(?:\((.*)\))?(.*)$", expression)
    if not match:
        return expression
    arguments = (match.group(1) or "").strip()
    suffix = match.group(2) or ""
    if not arguments:
        return "fun()" + suffix

    normalized = []
    for index, argument in enumerate(arguments.split(","), 1):
        argument = argument.strip()
        if not argument:
            continue
        if ":" in argument:
            normalized.append(argument)
        elif argument == "...":
            normalized.append("...:any")
        elif re.match(r"^[A-Za-z_]\w*$", argument) and argument not in {
                "nil", "any", "boolean", "number", "integer", "string",
                "userdata", "function", "thread", "table"}:
            normalized.append("%s:any" % argument)
        else:
            normalized.append("arg%d:any" % index)
    return "fun(%s)%s" % (", ".join(normalized), suffix)


def normalize_type(expression, metadata):
    expression = html.unescape(expression or "any").strip()
    # `function` is itself a valid broad LuaLS type. Only rewrite the legacy
    # callback-signature form `function(...)`; turning plain `function` into
    # `fun()` would incorrectly claim the callable accepts no arguments.
    if re.match(r"^function\s*\(", expression):
        expression = _normalize_legacy_function_type(expression)
    if re.match(r"^\[[^\[\]]+\]$", expression):
        expression = expression[1:-1].strip() + "[]"
    for source, target in metadata.get("type_replacements", {}).items():
        expression = _replace_type_identifier(expression, source, target)
    expression = re.sub(r"\s*\|\s*", "|", expression)
    expression = re.sub(r"\s*,\s*", ", ", expression)
    expression = re.sub(r"\b([A-Za-z_]\w*)\.\.\.", "...", expression)
    return expression


def join_types(types, metadata):
    values = [normalize_type(value, metadata) for value in types if value]
    return "|".join(values) if values else "any"


class _TypeExpressionParser:
    TOKEN = re.compile(
        r'\s*(?:(\.\.\.)|(\[\])|("(?:\\.|[^"\\])*")|'
        r'(-?\d+(?:\.\d+)?)|([A-Za-z_][A-Za-z0-9_.]*)|([\[\]{}()<>,:|?]))')

    def __init__(self, expression):
        self.expression = expression
        self.tokens = []
        self.references = []
        position = 0
        while position < len(expression):
            match = self.TOKEN.match(expression, position)
            if not match:
                raise ValueError("unexpected token at column %d" % (position + 1))
            self.tokens.append(next(group for group in match.groups() if group is not None))
            position = match.end()
        self.index = 0

    def peek(self):
        return self.tokens[self.index] if self.index < len(self.tokens) else None

    def take(self, expected=None):
        token = self.peek()
        if token is None:
            raise ValueError("unexpected end of expression")
        if expected is not None and token != expected:
            raise ValueError("expected '%s', got '%s'" % (expected, token))
        self.index += 1
        return token

    @staticmethod
    def is_identifier(token):
        return token is not None and re.match(r"^[A-Za-z_][A-Za-z0-9_.]*$", token)

    @staticmethod
    def is_literal(token):
        return token is not None and (
            token.startswith('"')
            or re.match(r"^-?\d+(?:\.\d+)?$", token))

    def parse(self):
        if not self.tokens:
            raise ValueError("empty expression")
        self.parse_union()
        if self.peek() is not None:
            raise ValueError("unexpected token '%s'" % self.peek())
        return self.references

    def parse_union(self):
        self.parse_postfix()
        while self.peek() == "|":
            self.take("|")
            self.parse_postfix()

    def parse_postfix(self):
        self.parse_primary()
        while self.peek() in ("[]", "?"):
            self.take()

    def parse_primary(self):
        token = self.peek()
        if token == "{":
            self.parse_structural_table()
        elif token == "(":
            self.parse_tuple_or_group()
        elif token == "fun":
            self.parse_function()
        elif self.is_literal(token):
            self.take()
        elif self.is_identifier(token):
            identifier = self.take()
            self.references.append(identifier)
            if self.peek() == "<":
                self.parse_generic_arguments(expected_count=2 if identifier == "table" else None)
        else:
            raise ValueError("expected a type, got '%s'" % token)

    def parse_generic_arguments(self, expected_count=None):
        self.take("<")
        count = 1
        self.parse_union()
        while self.peek() == ",":
            self.take(",")
            self.parse_union()
            count += 1
        self.take(">")
        if expected_count is not None and count != expected_count:
            raise ValueError("expected %d generic arguments, got %d" % (expected_count, count))

    def parse_structural_table(self):
        self.take("{")
        if self.peek() != "}":
            while True:
                if self.peek() == "[":
                    self.take("[")
                    field_name = self.take()
                    if not (
                            self.is_identifier(field_name)
                            or self.is_literal(field_name)):
                        raise ValueError(
                            "invalid table field '%s'" % field_name)
                    self.take("]")
                else:
                    field_name = self.take()
                    if not self.is_identifier(field_name):
                        raise ValueError(
                            "invalid table field '%s'" % field_name)
                if self.peek() == "?":
                    self.take("?")
                self.take(":")
                self.parse_union()
                if self.peek() != ",":
                    break
                self.take(",")
                if self.peek() == "}":
                    break
        self.take("}")

    def parse_tuple_or_group(self):
        self.take("(")
        self.parse_union()
        while self.peek() == ",":
            self.take(",")
            self.parse_union()
        self.take(")")

    def parse_function(self):
        self.take("fun")
        self.take("(")
        if self.peek() != ")":
            while True:
                name = self.take()
                if name != "..." and not self.is_identifier(name):
                    raise ValueError("invalid function parameter '%s'" % name)
                if self.peek() == "?":
                    self.take("?")
                self.take(":")
                self.parse_union()
                if self.peek() != ",":
                    break
                self.take(",")
        self.take(")")
        if self.peek() == ":":
            self.take(":")
            self.parse_union()


def _parse_type_expression(expression):
    return _TypeExpressionParser(expression).parse()


def _type_references(expression):
    return _parse_type_expression(expression)


def _is_valid_type_expression(expression):
    try:
        _parse_type_expression(expression)
        return True
    except ValueError:
        return False


def _contains_bare_table_type(expression):
    return bool(re.search(
        r"(?<![\w.])table(?![\w.]|\s*[<:])",
        expression))


def _canonical_name(document, element, metadata=None):
    name = element.name.strip()
    namespace = document.info.namespace.strip()
    if (
            namespace == "builtins"
            or "." in name
            or ":" in name
            or (metadata and name in metadata.get("global_symbols", ()))):
        return name
    return "%s.%s" % (namespace, name) if namespace else name


def _canonical_type_name(element):
    # Type declarations name type-only symbols, not fields in the document's
    # runtime namespace. Qualified type names must therefore be explicit.
    return element.name.strip()


def _canonical_alias_name(element, metadata):
    name = _canonical_type_name(element)
    return metadata.get("type_replacements", {}).get(name, name)


def _namespace_of(name):
    return name.rsplit(".", 1)[0] if "." in name else ""


def _field_name(name):
    return name.rsplit(".", 1)[-1]


def _root_namespace(name):
    return name.split(".", 1)[0] if "." in name else "builtins"


def _normalize_parameter_name(name):
    if "..." in name:
        return "..."
    return re.sub(r"\W", "_", name)


def _parameter_type(parameter, metadata):
    return join_types(parameter.types, metadata)


def _return_type(return_value, metadata):
    return join_types(return_value.types, metadata)


def _has_top_level_nil(expression):
    depth = 0
    for token in _TypeExpressionParser(expression).tokens:
        if token in ("<", "{", "("):
            depth += 1
        elif token in (">", "}", ")"):
            depth -= 1
        elif depth == 0 and token == "nil":
            return True
    return False


def _nilable_type(expression):
    if "fun(" in expression:
        return "(%s)|nil" % expression
    if expression == "any" or _has_top_level_nil(expression):
        return expression
    return "%s|nil" % expression


def _correlated_type(function_name, expression, metadata):
    constraint = metadata.get("generics", {}).get(function_name)
    return "T" if constraint and expression == constraint else expression


def _function_signature(element, metadata, include_names=True):
    parameters = []
    for parameter in element.parameters:
        name = _normalize_parameter_name(parameter.name)
        param_type = _parameter_type(parameter, metadata)
        if include_names:
            if parameter.is_optional and name != "...":
                param_type = _nilable_type(param_type)
            parameters.append("%s:%s" % (name, param_type))
        else:
            parameters.append(param_type)
    returns = [_return_type(value, metadata) for value in element.returnvalues]
    signature = "fun(%s)" % ", ".join(parameters)
    if returns:
        signature += ":%s" % (returns[0] if len(returns) == 1 else "(%s)" % ", ".join(returns))
    return signature


def _function_identity(element, metadata):
    parameter_types = [
        (_parameter_type(parameter, metadata), parameter.is_optional)
        for parameter in element.parameters
    ]
    return (
        tuple(parameter_types),
        tuple(_return_type(value, metadata) for value in element.returnvalues),
    )


def _function_stub_parameter_names(element):
    names = [_normalize_parameter_name(parameter.name) for parameter in element.parameters]
    if any(not re.match(r"^[A-Za-z_]\w*$", name) and name != "..." for name in names):
        return ["..."]
    if "..." in names:
        return names[:names.index("...") + 1]
    return names


def _function_stub_parameters(element):
    return ", ".join(_function_stub_parameter_names(element))


def _excluded_function(name, metadata):
    field = _field_name(name)
    if name in metadata.get("excluded_functions", []) or field in metadata.get("excluded_functions", []):
        return True
    for pattern in metadata.get("excluded_function_patterns", []):
        if fnmatch.fnmatch(name, pattern) or fnmatch.fnmatch(field, pattern):
            return True
    return False


def _method_target(name, metadata):
    field = _field_name(name)
    if ":" not in field:
        return None
    receiver, method_name = field.split(":", 1)
    class_name = metadata.get("method_classes", {}).get(receiver)
    return (class_name, method_name) if class_name else None


def _constant_value_type(name, element, enum_members, metadata):
    value_parameters = [
        parameter
        for parameter in element.parameters
        if parameter.name == "value"
    ]
    if value_parameters:
        if len(value_parameters) != 1:
            raise ValueError(
                "Constant %s must have at most one explicit value type" % name)
        return _parameter_type(value_parameters[0], metadata)
    for enum_name, enum in enum_members.items():
        if name in enum["members"]:
            return enum_name
    return "integer"


def _enum_value_type(element, metadata):
    if not element.parameters:
        return "integer"
    if len(element.parameters) != 1:
        raise ValueError(
            "Enum %s must have at most one value-type parameter"
            % element.name)
    return _parameter_type(element.parameters[0], metadata)


def _enum_member_name(enum_name, member_name):
    if "." in member_name:
        return member_name
    namespace = _namespace_of(enum_name)
    return "%s.%s" % (namespace, member_name) if namespace else member_name


def _collect_enum_members(constants, metadata, documented_enums):
    result = {}
    for enum_name, options in metadata.get("enums", {}).items():
        options = options or {}
        members = list(options.get("members", []))
        result[enum_name] = {
            "members": members,
            "member_elements": {},
            "value_type": options.get("value_type", "integer"),
            "source_path": None,
            "element": None,
        }
    for enum_name, (source_path, element) in documented_enums.items():
        members = [
            _enum_member_name(enum_name, member.name)
            for member in element.members
        ]
        source_enum = {
            "members": members,
            "member_elements": {
                _enum_member_name(enum_name, member.name): member
                for member in element.members
            },
            "value_type": _enum_value_type(element, metadata),
            "source_path": source_path,
            "element": element,
        }
        previous = result.get(enum_name)
        if previous and (
                previous["members"] != source_enum["members"]
                or previous["value_type"] != source_enum["value_type"]):
            raise ValueError(
                "%s: source enum %s conflicts with metadata"
                % (source_path, enum_name))
        result[enum_name] = source_enum
    return result


def _collect(documents, metadata):
    standard_namespaces = set(metadata.get("standard_namespaces", []))
    functions = defaultdict(lambda: defaultdict(list))
    values = defaultdict(dict)
    messages = defaultdict(dict)
    documented_classes = {}
    documented_aliases = {}
    documented_enums = {}
    class_methods = defaultdict(lambda: defaultdict(list))
    descriptions = {}
    constants = set()
    reference_namespaces = {}

    for source_path, document in documents:
        if not document.HasField("info") or document.info.language != "Lua":
            continue
        if document.info.namespace in standard_namespaces:
            continue

        document_namespace = document.info.namespace.strip()
        reference_namespaces[source_path] = document_namespace
        if document_namespace and "." not in document_namespace:
            descriptions.setdefault(
                document_namespace,
                document.info.description)

        for element in document.elements:
            name = _canonical_name(document, element, metadata)
            root = _root_namespace(name)
            if element.type == script_doc_ddf_pb2.FUNCTION:
                method_target = _method_target(name, metadata)
                if method_target:
                    class_name, method_name = method_target
                    class_methods[class_name][method_name].append((source_path, element))
                elif not _excluded_function(name, metadata):
                    functions[root][name].append((source_path, element))
            elif element.type in (script_doc_ddf_pb2.CONSTANT, script_doc_ddf_pb2.VARIABLE):
                values[root][name] = (source_path, element)
                if element.type == script_doc_ddf_pb2.CONSTANT:
                    constants.add(name)
            elif element.type == script_doc_ddf_pb2.MESSAGE:
                class_name = "message.%s.%s" % (document.info.namespace, element.name.rsplit(".", 1)[-1])
                previous = messages[root].get(class_name)
                if previous:
                    previous_path, previous_element = previous
                    previous_fields = [
                        (field.name, tuple(field.types), field.is_optional)
                        for field in previous_element.parameters
                    ]
                    fields = [
                        (field.name, tuple(field.types), field.is_optional)
                        for field in element.parameters
                    ]
                    if fields != previous_fields:
                        raise ValueError(
                            "%s: conflicting duplicate message %s (previously defined in %s)"
                            % (source_path, class_name, previous_path))
                else:
                    messages[root][class_name] = (source_path, element)
            elif element.type == script_doc_ddf_pb2.TYPEDEF:
                alias_name = _canonical_alias_name(element, metadata)
                if len(element.parameters) != 1:
                    raise ValueError(
                        "%s: typedef %s must have exactly one value parameter"
                        % (source_path, alias_name))
                alias_type = _parameter_type(element.parameters[0], metadata)
                previous = documented_aliases.get(alias_name)
                if previous:
                    previous_path, _, previous_type = previous
                    if previous_type != alias_type:
                        raise ValueError(
                            "%s: conflicting duplicate typedef %s "
                            "(previously defined in %s)"
                            % (source_path, alias_name, previous_path))
                else:
                    documented_aliases[alias_name] = (
                        source_path,
                        element,
                        alias_type)
            elif element.type == script_doc_ddf_pb2.ENUM:
                for member in element.members:
                    constants.add(_enum_member_name(name, member.name))
                previous = documented_enums.get(name)
                if previous:
                    previous_path, previous_element = previous
                    previous_members = [
                        member.name for member in previous_element.members
                    ]
                    members = [member.name for member in element.members]
                    if (
                            previous_members != members
                            or _enum_value_type(previous_element, metadata)
                            != _enum_value_type(element, metadata)):
                        raise ValueError(
                            "%s: conflicting duplicate enum %s "
                            "(previously defined in %s)"
                            % (source_path, name, previous_path))
                else:
                    documented_enums[name] = (source_path, element)
            elif element.type in (script_doc_ddf_pb2.STRUCT, script_doc_ddf_pb2.CLASS):
                name = _canonical_type_name(element)
                previous = documented_classes.get(name)
                if previous:
                    previous_path, previous_element = previous
                    previous_fields = [
                        (member.name, member.type)
                        for member in previous_element.members
                    ]
                    fields = [
                        (member.name, member.type)
                        for member in element.members
                    ]
                    if fields != previous_fields:
                        raise ValueError(
                            "%s: conflicting duplicate class %s (previously defined in %s)"
                            % (source_path, name, previous_path))
                else:
                    documented_classes[name] = (source_path, element)

    return (
        functions,
        values,
        messages,
        documented_classes,
        documented_aliases,
        documented_enums,
        class_methods,
        descriptions,
        constants,
        reference_namespaces)


def _namespace_sets(functions, values, enum_members):
    by_root = defaultdict(set)
    for root, root_functions in functions.items():
        for name in root_functions:
            namespace = _namespace_of(name)
            while namespace:
                by_root[root].add(namespace)
                namespace = _namespace_of(namespace)
    for root, root_values in values.items():
        for name in root_values:
            namespace = _namespace_of(name)
            while namespace:
                by_root[root].add(namespace)
                namespace = _namespace_of(namespace)
    for enum in enum_members.values():
        for name in enum["members"]:
            namespace = _namespace_of(name)
            root = _root_namespace(name)
            while namespace:
                by_root[root].add(namespace)
                namespace = _namespace_of(namespace)
    return by_root


def _render_namespace(
        namespace,
        child_namespaces,
        fields,
        description,
        reference_namespaces):
    lines = ["---@class defold_api.%s" % namespace]
    if description:
        lines.extend(lua_doc_lines(description))
    for child in sorted(child_namespaces):
        lines.append("---@field %s defold_api.%s" % (_field_name(child), child))
    for field_name, field_type, source_path, element, member in sorted(
            fields,
            key=lambda field: field[0]):
        reference_url = (
            _reference_url(
                reference_namespaces.get(source_path),
                element)
            if element is not None
            else None)
        if member is None:
            lines.extend(_element_doc_lines(
                element,
                reference_url=reference_url))
        else:
            lines.extend(lua_doc_lines(member.doc))
            _append_reference_link(lines, reference_url)
        lines.append("---@field %s %s" % (field_name, field_type))
    lines.append("%s = {}" % namespace)
    return lines


def _render_function(name, variants, metadata, reference_namespaces):
    # Give each overload its own stub so LuaLS preserves its documentation.
    groups = {}
    for source_path, element in variants:
        groups.setdefault(_function_identity(element, metadata), []).append((source_path, element))

    lines = []
    for index, ((source_path, element), *duplicates) in enumerate(groups.values()):
        if index:
            lines.append("")
        lines.extend(_element_doc_lines(element, (other for _, other in duplicates)))
        stub_parameter_names = _function_stub_parameter_names(element)
        if len(stub_parameter_names) != len(element.parameters):
            lines.append("---@overload %s" % _function_signature(element, metadata))
        if index == 0:
            for overload in metadata.get("function_overloads", {}).get(name, []):
                lines.append("---@overload %s" % normalize_type(overload, metadata))
        generic = metadata.get("generics", {}).get(name)
        if generic:
            lines.append("---@generic T: %s" % generic)
        for parameter in element.parameters[:len(stub_parameter_names)]:
            param_name = _normalize_parameter_name(parameter.name)
            param_type = _correlated_type(name, _parameter_type(parameter, metadata), metadata)
            if parameter.is_optional and param_name != "...":
                param_type = _nilable_type(param_type)
            doc = lua_doc_text(parameter.doc).replace("\n", " ")
            lines.append("---@param %s %s%s" % (
                param_name,
                param_type,
                " " + doc if doc else ""))
        for return_value in element.returnvalues:
            if return_value.name == "...":
                lines.append("---@return ...")
                continue
            doc = lua_doc_text(return_value.doc).replace("\n", " ")
            name_part = " %s" % return_value.name if return_value.name else ""
            lines.append("---@return %s%s%s" % (
                _correlated_type(name, _return_type(return_value, metadata), metadata),
                name_part,
                " " + doc if doc else ""))
        _append_reference_link(
            lines,
            _reference_url(reference_namespaces.get(source_path), element))
        lines.append("function %s(%s) end" % (name, _function_stub_parameters(element)))
    return lines


def _render_message(
        class_name,
        source_path,
        element,
        metadata,
        reference_namespaces):
    lines = ["---@class %s" % class_name]
    lines.extend(_element_doc_lines(
        element,
        reference_url=_reference_url(
            reference_namespaces.get(source_path),
            element)))
    for parameter in element.parameters:
        name = _normalize_parameter_name(parameter.name)
        if parameter.is_optional:
            name += "?"
        doc = lua_doc_text(parameter.doc).replace("\n", " ")
        lines.append("---@field %s %s%s" % (
            name,
            _parameter_type(parameter, metadata),
            " " + doc if doc else ""))
    return lines


def _render_documented_class(
        class_name,
        source_path,
        element,
        metadata,
        reference_namespaces):
    lines = ["---@class %s" % class_name]
    lines.extend(_element_doc_lines(
        element,
        reference_url=_reference_url(
            reference_namespaces.get(source_path),
            element)))
    for member in element.members:
        if not re.match(
                r"^(?:[A-Za-z_]\w*\??|\[(?:string|integer)\])$",
                member.name):
            raise ValueError(
                "Class %s has invalid member name '%s'"
                % (class_name, member.name))
        description = lua_doc_text(member.doc).replace("\n", " ")
        lines.append("---@field %s %s%s" % (
            member.name,
            normalize_type(member.type, metadata),
            " " + description if description else ""))
    return lines


def _method_signature(class_name, element, metadata):
    parameters = ["self:%s" % class_name]
    for parameter in element.parameters:
        name = _normalize_parameter_name(parameter.name)
        if parameter.is_optional and name != "...":
            name += "?"
        parameters.append("%s:%s" % (name, _parameter_type(parameter, metadata)))
    returns = [_return_type(value, metadata) for value in element.returnvalues]
    signature = "fun(%s)" % ", ".join(parameters)
    if returns:
        signature += ":%s" % (
            returns[0] if len(returns) == 1 else "(%s)" % ", ".join(returns))
    return signature


def _render_class_method(
        class_name,
        method_name,
        variants,
        metadata,
        reference_namespaces):
    signatures = []
    for _, element in variants:
        signature = _method_signature(class_name, element, metadata)
        if signature not in signatures:
            signatures.append(signature)
    source_path, primary = variants[0]
    description = lua_doc_text(primary.description or primary.brief).replace("\n", " ")
    documentation = [description] if description else []
    reference_url = _reference_url(
        reference_namespaces.get(source_path),
        primary)
    if reference_url:
        documentation.append("[Open in Browser](%s)" % reference_url)
    return "---@field %s %s%s" % (
        method_name,
        "|".join(signatures),
        " " + " ".join(documentation) if documentation else "")


def _class_operator_variants(class_name, operator, operator_data):
    sequence_types = (list, tuple)
    if not isinstance(operator_data, sequence_types):
        raise ValueError(
            "Metadata class operator '%s.%s' must be a pair or list of pairs"
            % (class_name, operator))

    if (
            len(operator_data) == 2
            and not any(
                isinstance(value, sequence_types)
                for value in operator_data)):
        variants = [operator_data]
    else:
        variants = operator_data

    if not variants:
        raise ValueError(
            "Metadata class operator '%s.%s' must define at least one variant"
            % (class_name, operator))

    result = []
    for index, variant in enumerate(variants, 1):
        if not isinstance(variant, sequence_types) or len(variant) != 2:
            raise ValueError(
                "Metadata class operator '%s.%s' variant %d must be a "
                "two-item pair"
                % (class_name, operator, index))
        parameter_type, result_type = variant
        if parameter_type is not None and not isinstance(parameter_type, str):
            raise ValueError(
                "Metadata class operator '%s.%s' variant %d parameter must "
                "be a type string or null"
                % (class_name, operator, index))
        if not isinstance(result_type, str):
            raise ValueError(
                "Metadata class operator '%s.%s' variant %d result must be "
                "a type string"
                % (class_name, operator, index))
        result.append((parameter_type, result_type))
    return result


def _render_enum(enum_name, enum, reference_namespaces):
    backing_type = "defold_enum.%s" % enum_name
    backing_variable = "__defold_enum_%s" % re.sub(r"\W", "_", enum_name)
    lines = [
        "---@enum %s: %s" % (backing_type, enum["value_type"]),
        "local %s = {" % backing_variable,
    ]
    lines.extend(
        "    %s = nil," % _field_name(member)
        for member in enum["members"])
    lines.extend(["}", ""])
    if enum["element"]:
        lines.extend(_element_doc_lines(
            enum["element"],
            reference_url=_reference_url(
                reference_namespaces.get(enum["source_path"]),
                enum["element"])))
    lines.append("---@alias %s %s" % (enum_name, backing_type))
    lines.extend("---| `%s`" % member for member in enum["members"])
    return lines


def _render_module(
        root,
        functions,
        values,
        namespaces,
        descriptions,
        enum_members,
        metadata,
        reference_namespaces):
    lines = [GENERATED_NOTICE.rstrip(), ""]
    namespace_fields = defaultdict(list)
    child_namespaces = defaultdict(set)

    for namespace in namespaces:
        parent = _namespace_of(namespace)
        if parent:
            child_namespaces[parent].add(namespace)

    for name, (source_path, element) in values.items():
        namespace = _namespace_of(name)
        if not namespace:
            continue
        value_type = "any"
        if element.type == script_doc_ddf_pb2.CONSTANT:
            value_type = _constant_value_type(
                name,
                element,
                enum_members,
                metadata)
        namespace_fields[namespace].append(
            (_field_name(name), value_type, source_path, element, None))

    for enum_name, enum in enum_members.items():
        for name in enum["members"]:
            if name in values:
                continue
            namespace = _namespace_of(name)
            if not namespace:
                continue
            member = enum["member_elements"].get(name)
            member_type = (
                normalize_type(member.type, metadata)
                if member is not None and member.type
                else enum_name)
            namespace_fields[namespace].append((
                _field_name(name),
                member_type,
                enum["source_path"],
                enum["element"],
                member))

    for namespace in sorted(namespaces, key=lambda value: (value.count("."), value)):
        description = descriptions.get(root, "") if namespace == root else ""
        lines.extend(_render_namespace(
            namespace,
            child_namespaces.get(namespace, set()),
            namespace_fields.get(namespace, []),
            description,
            reference_namespaces))
        lines.append("")

    for enum_name, enum in sorted(enum_members.items()):
        if _root_namespace(enum_name) == root and enum["members"]:
            lines.extend(_render_enum(
                enum_name,
                enum,
                reference_namespaces))
            lines.append("")

    for name, variants in sorted(functions.items()):
        lines.extend(_render_function(
            name,
            variants,
            metadata,
            reference_namespaces))
        lines.append("")

    for name, (source_path, element) in sorted(values.items()):
        if "." not in name:
            lines.extend(_element_doc_lines(
                element,
                reference_url=_reference_url(
                    reference_namespaces.get(source_path),
                    element)))
            lines.append("---@type %s" % (
                _constant_value_type(name, element, enum_members, metadata)
                if element.type == script_doc_ddf_pb2.CONSTANT
                else "any"))
            lines.append("%s = nil" % name)
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def _render_meta(
        metadata,
        messages,
        documented_classes,
        documented_aliases,
        class_methods,
        reference_namespaces):
    lines = [GENERATED_NOTICE.rstrip(), ""]
    aliases = dict(metadata.get("aliases", {}))
    for name, (source_path, _, target) in documented_aliases.items():
        previous = aliases.get(name)
        if previous is not None and previous != target:
            raise ValueError(
                "%s: source typedef %s conflicts with metadata alias"
                % (source_path, name))
        aliases[name] = target

    class_names = (
        set(metadata.get("classes", {}))
        | set(documented_classes)
        | set(class_methods))
    class_aliases = set(aliases) & class_names

    for name, target in sorted(aliases.items()):
        if name in class_aliases:
            continue
        documented_alias = documented_aliases.get(name)
        if documented_alias:
            source_path, element, _ = documented_alias
            lines.extend(_element_doc_lines(
                element,
                reference_url=_reference_url(
                    reference_namespaces.get(source_path),
                    element)))
        lines.append("---@alias %s %s" % (name, target))
    if aliases:
        lines.append("")

    duplicate_class_names = {
        class_name
        for class_name in set(metadata.get("classes", {})) & set(documented_classes)
        if (metadata["classes"][class_name].get("fields") or {})
    }
    if duplicate_class_names:
        raise ValueError(
            "Class fields must be defined in source documentation or metadata, not both: %s"
            % ", ".join(sorted(duplicate_class_names)))

    for class_name in sorted(class_names):
        documented_class = documented_classes.get(class_name)
        if documented_class:
            source_path, element = documented_class
            lines.extend(_render_documented_class(
                class_name,
                source_path,
                element,
                metadata,
                reference_namespaces))
        class_data = metadata.get("classes", {}).get(class_name) or {}
        if not documented_class:
            documented_alias = documented_aliases.get(class_name)
            if documented_alias:
                source_path, element, _ = documented_alias
                lines.extend(_element_doc_lines(
                    element,
                    reference_url=_reference_url(
                        reference_namespaces.get(source_path),
                        element)))
            base = aliases.get(class_name)
            lines.append("---@class %s%s" % (
                class_name,
                ": %s" % base if base else ""))
        for field_name, field_type in sorted((class_data.get("fields") or {}).items()):
            if not isinstance(field_type, str):
                raise ValueError(
                    "Metadata class field '%s.%s' must be a type string"
                    % (class_name, field_name))
            lines.append("---@field %s %s" % (field_name, field_type))
        for method_name, variants in sorted(class_methods.get(class_name, {}).items()):
            lines.append(_render_class_method(
                class_name,
                method_name,
                variants,
                metadata,
                reference_namespaces))
        for operator, operator_data in sorted((class_data.get("operators") or {}).items()):
            for parameter_type, result_type in _class_operator_variants(
                    class_name,
                    operator,
                    operator_data):
                if parameter_type is None:
                    lines.append("---@operator %s: %s" % (operator, result_type))
                else:
                    lines.append("---@operator %s(%s): %s" % (operator, parameter_type, result_type))
        lines.append("")

    for root in sorted(messages):
        for class_name, (source_path, element) in sorted(messages[root].items()):
            lines.extend(_render_message(
                class_name,
                source_path,
                element,
                metadata,
                reference_namespaces))
            lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def _known_annotation_types(
        metadata,
        enum_members,
        messages,
        documented_classes,
        documented_aliases,
        class_methods):
    known = set(LUA_BUILTIN_TYPES | LUA_LITERAL_TYPES)
    known.update(metadata.get("aliases", {}).keys())
    known.update(metadata.get("classes", {}).keys())
    known.update(documented_classes.keys())
    known.update(documented_aliases.keys())
    known.update(class_methods.keys())
    known.update(enum_members.keys())
    for enum in enum_members.values():
        known.update(enum["members"])
    for root_messages in messages.values():
        known.update(root_messages.keys())
    known.add("T")
    return known


def _validate_types(
        functions,
        values,
        messages,
        documented_classes,
        documented_aliases,
        class_methods,
        metadata,
        enum_members,
        constants,
        metadata_path):
    known = _known_annotation_types(
        metadata,
        enum_members,
        messages,
        documented_classes,
        documented_aliases,
        class_methods)
    errors = []
    standalone_constants = {
        name: source_path
        for root_values in values.values()
        for name, (source_path, element) in root_values.items()
        if element.type == script_doc_ddf_pb2.CONSTANT
    }

    def validate(expression, source_path, symbol):
        if not _is_valid_type_expression(expression):
            errors.append("%s: %s has invalid type expression '%s'" % (source_path, symbol, expression))
            return
        if _contains_bare_table_type(expression):
            errors.append(
                "%s: %s uses bare table type in '%s'; use an array, a "
                "structural record, or table<key, value>"
                % (source_path, symbol, expression))
        for reference in _type_references(expression):
            if reference not in known:
                errors.append("%s: %s references unknown type '%s' in '%s'" % (
                    source_path, symbol, reference, expression))

    for root_functions in functions.values():
        for name, variants in root_functions.items():
            for source_path, element in variants:
                for parameter in element.parameters:
                    validate(_parameter_type(parameter, metadata), source_path, "%s parameter %s" % (name, parameter.name))
                for return_value in element.returnvalues:
                    validate(_return_type(return_value, metadata), source_path, "%s return %s" % (name, return_value.name))
    for root_values in values.values():
        for name, (source_path, element) in root_values.items():
            value_parameters = [
                parameter
                for parameter in element.parameters
                if parameter.name == "value"
            ]
            if element.type == script_doc_ddf_pb2.CONSTANT:
                if value_parameters:
                    if len(value_parameters) != 1:
                        errors.append(
                            "%s: constant %s must have at most one explicit value type"
                            % (source_path, name))
                    else:
                        validate(
                            _parameter_type(value_parameters[0], metadata),
                            source_path,
                            "constant %s" % name)
                elif not any(
                        name in enum["members"]
                        for enum in enum_members.values()):
                    errors.append(
                        "%s: constant %s must belong to an enum or declare "
                        "an explicit value type"
                        % (source_path, name))
    for root_messages in messages.values():
        for name, (source_path, element) in root_messages.items():
            for parameter in element.parameters:
                validate(_parameter_type(parameter, metadata), source_path, "%s field %s" % (name, parameter.name))
    for class_name, (source_path, element) in documented_classes.items():
        if (
                element.type == script_doc_ddf_pb2.STRUCT
                and not element.members):
            errors.append(
                "%s: struct %s must declare at least one explicit member"
                % (source_path, class_name))
        for member in element.members:
            validate(
                normalize_type(member.type, metadata),
                source_path,
                "%s field %s" % (class_name, member.name))
    for alias_name, (source_path, _, alias_type) in documented_aliases.items():
        validate(alias_type, source_path, "typedef %s" % alias_name)
    for class_name, methods in class_methods.items():
        for method_name, variants in methods.items():
            for source_path, element in variants:
                for parameter in element.parameters:
                    validate(
                        _parameter_type(parameter, metadata),
                        source_path,
                        "%s:%s parameter %s" % (
                            class_name,
                            method_name,
                            parameter.name))
                for return_value in element.returnvalues:
                    validate(
                        _return_type(return_value, metadata),
                        source_path,
                        "%s:%s return %s" % (
                            class_name,
                            method_name,
                            return_value.name))

    for enum_name, enum in enum_members.items():
        if not enum["members"]:
            source = enum["source_path"] or metadata_path
            errors.append(
                "%s: enum '%s' must declare at least one explicit member"
                % (source, enum_name))
        for member in enum["members"]:
            if member not in constants:
                source = enum["source_path"] or metadata_path
                errors.append(
                    "%s: enum %s references missing constant %s"
                    % (source, enum_name, member))
        for member_name in enum["member_elements"]:
            duplicate_source = standalone_constants.get(member_name)
            if duplicate_source:
                errors.append(
                    "%s: enum %s member %s is also declared as a standalone "
                    "constant; use only @member for source-defined enums"
                    % (duplicate_source, enum_name, member_name))
        for member in enum["member_elements"].values():
            if member.type:
                validate(
                    normalize_type(member.type, metadata),
                    enum["source_path"] or metadata_path,
                    "enum %s member %s" % (enum_name, member.name))
        validate(
            enum["value_type"],
            enum["source_path"] or metadata_path,
            "enum %s" % enum_name)

    for alias_name, alias_type in metadata.get("aliases", {}).items():
        validate(alias_type, metadata_path, "alias %s" % alias_name)
    for class_name, class_data in metadata.get("classes", {}).items():
        for field_name, field_type in (class_data.get("fields") or {}).items():
            if not isinstance(field_type, str):
                errors.append(
                    "%s: %s field %s must be a type string"
                    % (metadata_path, class_name, field_name))
                continue
            validate(field_type, metadata_path, "%s field %s" % (class_name, field_name))
        for operator, operator_data in (class_data.get("operators") or {}).items():
            for parameter_type, result_type in _class_operator_variants(
                    class_name,
                    operator,
                    operator_data):
                if parameter_type is not None:
                    validate(parameter_type, metadata_path, "%s operator %s parameter" % (class_name, operator))
                validate(result_type, metadata_path, "%s operator %s result" % (class_name, operator))
    for function_name, constraint in metadata.get("generics", {}).items():
        validate(constraint, metadata_path, "%s generic constraint" % function_name)
    for function_name, overloads in metadata.get("function_overloads", {}).items():
        for overload in overloads:
            validate(
                normalize_type(overload, metadata),
                metadata_path,
                "%s metadata overload" % function_name)

    if errors:
        raise ValueError("Lua annotation validation failed:\n" + "\n".join("  " + error for error in errors))


def generate(
        documents,
        output_dir,
        metadata_path,
        strict=True,
        context="all",
        extension=".lua"):
    documents = list(documents)
    metadata = load_metadata(metadata_path)

    all_collected = _collect(documents, metadata)
    (
        all_functions,
        all_values,
        all_messages,
        all_documented_classes,
        all_documented_aliases,
        all_documented_enums,
        all_class_methods,
        _,
        all_constants,
        _,
    ) = all_collected
    all_enum_members = _collect_enum_members(
        all_constants,
        metadata,
        all_documented_enums)

    if strict:
        _validate_types(
            all_functions,
            all_values,
            all_messages,
            all_documented_classes,
            all_documented_aliases,
            all_class_methods,
            metadata,
            all_enum_members,
            all_constants,
            str(metadata_path))

    context_documents = _documents_for_context(documents, context)
    context_metadata = _metadata_for_context(metadata, context)
    collected = (
        all_collected
        if context_documents is documents
        else _collect(context_documents, context_metadata))
    (
        functions,
        values,
        messages,
        documented_classes,
        documented_aliases,
        documented_enums,
        class_methods,
        descriptions,
        constants,
        reference_namespaces,
    ) = collected
    enum_members = _collect_enum_members(
        constants,
        context_metadata,
        documented_enums)
    namespaces = _namespace_sets(functions, values, enum_members)

    outputs = {
        "meta%s" % extension: _render_meta(
            context_metadata,
            messages,
            documented_classes,
            documented_aliases,
            class_methods,
            reference_namespaces)}
    roots = sorted(set(functions) | set(values) | set(namespaces))
    for root in roots:
        root_namespaces = namespaces.get(root, set())
        if root != "builtins" and root not in root_namespaces:
            root_namespaces = set(root_namespaces)
            root_namespaces.add(root)
        content = _render_module(
            root,
            functions.get(root, {}),
            values.get(root, {}),
            root_namespaces,
            descriptions,
            enum_members,
            context_metadata,
            reference_namespaces)
        if content.strip():
            outputs["%s%s" % (root, extension)] = content

    output_dir = Path(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    for name, content in outputs.items():
        write_if_changed(output_dir / name, content)
    for existing in output_dir.glob("*%s" % extension):
        if existing.name not in outputs:
            existing.unlink()
    return sorted(outputs)
