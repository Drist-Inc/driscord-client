#!/usr/bin/env python3
"""Generates the API's types from its hand-written OpenAPI schemas.

Reads docs/definitions/*.yaml and docs/api/*.yaml and writes

- with --cpp-out DIR: DIR/{schemas,operations}.{hpp,cpp}, C++ structs,
  enums, tagged unions, limits and typed operations over reflect-cpp,
  Qt-free (library driscord_api_gen, which CMake generates into the build
  tree's api/gen/), all in namespace handlers (userver's way: never taken
  for a type of our own), but for the specializations of EnumNames,
  which stand beside their primary templates in driscord::api,
  the hand-written ground (shared/api/gen_support.hpp);
- with --go-out DIR: Go DTOs and schema validation in package wire.

The outputs are generated at every build and never committed. A file is
written only when its text changes, so an unchanged output rebuilds nothing.
Needs python3 >= 3.9 with PyYAML (pip install pyyaml, or the distro package).

Mapping (C++):

- An object schema is a struct/model named as in the YAML; a name defined in
  two files gets its file's stem in PascalCase as a prefix, except in
  docs/definitions. A string enum is an enum (C++: the wire values plus
  Unknown, which an unknown name reads as, logged); an inline enum property
  is an enum named struct + property, unless it is a union's discriminator:
  then it is the struct's tag (a generated Reflector with a Literal). Every
  oneOf is a C++ std::variant. Discriminators are read and written by
  generated Reflectors. Without a discriminator alternatives are tried
  in schema order; the first strictly readable alternative wins, or reading fails. A
  named scalar (string, integer) is no type of its own: it gives its limits
  (`limits::k<Name>`).
- `x-cpp-id: <Name>` on an integer or string schema (named, or a field's) makes
  it a strong id in C++: `handlers::<Name>`, generated as
  `driscord::Id<<Name>Tag, std::int64_t | std::string>` (shared/utils/id.hpp),
  the bare value on the wire; path parameters of it are taken as it. Two ids
  never mix.
- Data files with info.x-cpp-json: false and x-cpp-only: true produce one
  header per file, without JSON support. x-cpp-namespace selects the namespace;
  x-cpp-includes lists dependencies, x-cpp-type names existing pure value types,
  and x-cpp-aliases preserves nested type aliases. Data defaults initialize fields.
- A file whose `info` says `x-cpp-only: true` is generated for C++ only.
- Every C++ field starts empty (`{ }`, 0, false), so a designated
  initializer may leave any out.
- required -> T; required + nullable -> Nullable<T> (null <-> empty);
  not required -> std::optional<T> (left out when empty; null reads as
  missing); not required + nullable -> std::optional<Nullable<T>>. A schema
  default is not applied (it is exported as `defaults::k<Struct><Field>`).
- integer -> std::int64_t; date-time -> std::string; email -> std::string;
  an untyped value or a free-form object -> rfl::Generic; a oneOf without a
  discriminator -> std::variant; format binary is no JSON: a schema holding it is
  not generated, and its operations carry no body.
- Limits (minLength, maxLength, pattern, x-strip, x-max-utf8-bytes,
  minimum, maximum, maxItems): exported for every named scalar and for every
  field of a struct the API receives (request bodies and the gateway's client
  frames, which `x-inbound: true` marks). A `oneOf` of `required` lists on an
  object is "exactly one of": C++ holds both optional.
- HTTP operationId is the stable method name. Each operation becomes a
  PascalCase aggregate with named path fields, body or owned file, Reply
  and static method/path/auth/status/body/retry traits. encode(op) owns the
  wire request; decode_<operation>(Request) restores it (also for FakeApi).
  Names colliding with schema types or traits fail generation.
  info.x-service selects RestApi, InternalApi or TelemetryApi; their methods call
  api::call over the common api::Client port.
  GET/PUT/DELETE are retry-safe; POST only with x-retry-safe: true on the
  operation; PATCH is not.
  security: [] is anonymous; HTTP bearer requires the application's token.
  WebSocket upgrades can also declare a browser-managed cookie credential.
  Reply is the 2xx schema, NoContent or Binary (owned bytes).
  WebSocket operations stay target builders, query and path readers.
  Query arrays use form/explode=false.

Go mapping:

- API JSON objects, enums and scalar aliases are emitted in package wire.
  C++-only schemas and binary upload bodies are excluded. Integers use int64,
  date-time uses time.Time, and free-form JSON uses json.RawMessage.
- Required nullable fields use pointers. Optional fields use Field[T], which
  records omitted, explicit null and supplied values separately. Object JSON
  methods reject missing required fields, forbidden nulls and unknown properties
  when additionalProperties is false. Array element nullability is checked too.
- Validate applies schema limits and x-strip in place, returning ValidationErrors
  with field names, rule names and messages, without supplied values. Email
  normalization remains with the API's auth validation.
- Tagged and untagged unions have typed members and custom JSON methods. Defaults
  populate optional values during decoding without changing their presence.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

try:
    import yaml
except ImportError:
    sys.exit("gen_api: PyYAML is missing: pip install pyyaml (or the distro's python3-yaml)")

ROOT = Path(__file__).resolve().parent.parent

DEFINITIONS = ROOT / "docs" / "definitions"
API = ROOT / "docs" / "api"

BANNER = "Generated by scripts/gen_api.py from docs/api; do not edit."
# C++: what is generated is in namespace handlers; what it stands on
# (shared/api/gen_support.hpp, shared/api/request.hpp) in driscord::api.
CPP_API = "driscord::api::"

CPP_KEYWORDS = {
    "alignas", "alignof", "and", "asm", "auto", "bool", "break", "case", "catch", "char", "class",
    "concept", "const", "consteval", "constexpr", "constinit", "continue", "co_await", "co_return",
    "co_yield", "decltype", "default", "delete", "do", "double", "else", "enum", "explicit", "export",
    "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable",
    "namespace", "new", "noexcept", "not", "nullptr", "operator", "or", "private", "protected",
    "public", "register", "requires", "return", "short", "signed", "sizeof", "static", "struct",
    "switch", "template", "this", "throw", "true", "try", "typedef", "typeid", "typename", "union",
    "unsigned", "using", "virtual", "void", "volatile", "while", "xor",
}

METHODS = ("get", "put", "post", "patch", "delete")


class SchemaError(Exception):
    pass


# --------------------------------------------------------------------------
# Loading


@dataclass
class Named:
    file: str  # relative to ROOT
    key: str  # the name in the YAML
    schema: dict
    kind: str  # object, enum, union, scalar, binary
    name: str = ""  # final name


@dataclass
class Type:
    kind: str  # int, string, bool, struct, enum, union, array, any, variant, binary, tag
    name: str | None = None  # struct/enum/union
    items: Type | None = None
    alternatives: list[Type] = field(default_factory=list)
    nullable: bool = False
    limits: dict = field(default_factory=dict)
    fmt: str | None = None
    default: object = None
    has_default: bool = False
    scalar: str | None = None  # the named scalar it is, limits unchanged
    values: list[str] = field(default_factory=list)  # an inline enum's
    cpp_id: str | None = None  # x-cpp-id: the driscord::Id it is in C++


@dataclass
class Field:
    name: str
    type: Type
    required: bool


@dataclass
class Struct:
    named: Named
    fields: list[Field] = field(default_factory=list)
    tag: tuple[str, str] | None = None  # (property, value)
    exactly_one_of: list[str] = field(default_factory=list)
    inbound: bool = False


@dataclass
class Enum:
    name: str
    file: str
    values: list[str]


@dataclass
class Union:
    named: Named
    discriminator: str
    members: list[str]  # struct names
    inbound: bool = False


@dataclass
class Param:
    name: str
    type: Type


@dataclass
class Operation:
    file: str
    method: str
    path: str
    name: str = ""
    params: list[Param] = field(default_factory=list)
    query: list[Field] = field(default_factory=list)
    body: str | None = None  # json, multipart
    body_type: Type | None = None
    reply: Type | None = None
    reply_kind: str = "json"  # json, none, binary
    anonymous: bool = False
    bearer: bool = True
    websocket: bool = False
    explicit_name: str = ""
    success_status: int = 200
    multipart_fields: list[str] = field(default_factory=list)
    service: str = ""
    retry_safe: bool = False


def source_files() -> list[Path]:
    return sorted(DEFINITIONS.rglob("*.yaml")) + sorted(API.glob("*.yaml"))


def rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def pascal(text: str) -> str:
    return "".join(part[:1].upper() + part[1:] for part in re.split(r"[^A-Za-z0-9]+", text) if part)


def snake(text: str) -> str:
    text = re.sub(r"(?<=[a-z0-9])([A-Z])", r"_\1", text)
    return re.sub(r"[^A-Za-z0-9]+", "_", text).strip("_").lower()


class Spec:
    def __init__(self) -> None:
        self.docs: dict[str, dict] = {}
        for path in source_files():
            with path.open(encoding="utf-8") as stream:
                self.docs[rel(path)] = yaml.safe_load(stream)
        self.data_docs = {file: doc for file, doc in self.docs.items()
                          if (doc.get("info") or {}).get("x-cpp-json") is False}
        for file, doc in self.data_docs.items():
            if not (doc.get("info") or {}).get("x-cpp-only"):
                raise SchemaError(f"{file}: data without JSON must be C++ only")
            del self.docs[file]
        for doc in self.docs.values():
            schemas = (doc.get("components") or {}).get("schemas") or {}

            def expand(schema: dict, name: str) -> None:
                for index, alt in enumerate(schema.get("oneOf", [])):
                    if "properties" in alt or alt.get("type") == "object" or "enum" in alt:
                        key = f"{name}Alternative{index + 1}"
                        if key in schemas:
                            raise SchemaError(f"{key} is defined twice")
                        schemas[key] = alt
                        schema["oneOf"][index] = {"$ref": f"#/components/schemas/{key}"}
                        expand(alt, key)
                for prop, value in schema.get("properties", {}).items():
                    expand(value, name + pascal(prop))
                if "items" in schema:
                    expand(schema["items"], name + "Item")

            for key, schema in list(schemas.items()):
                expand(schema, key)
        self.named: dict[tuple[str, str], Named] = {}
        for file, doc in self.docs.items():
            for key, schema in ((doc.get("components") or {}).get("schemas") or {}).items():
                self.named[(file, key)] = Named(file, key, schema, self.classify(schema))
        self.assign_names()
        self.structs: dict[str, Struct] = {}
        self.enums: dict[str, Enum] = {}
        self.unions: dict[str, Union] = {}
        self.scalars: dict[str, tuple[Named, Type]] = {}
        self.operations: list[Operation] = []
        self.ids: dict[str, str] = {}  # x-cpp-id name -> C++ value type
        self.cpp_only = {file for file, doc in self.docs.items() if (doc.get("info") or {}).get("x-cpp-only")}

    @staticmethod
    def classify(schema: dict) -> str:
        if "oneOf" in schema and "discriminator" in schema:
            return "union"
        if schema.get("type") == "object" or "properties" in schema:
            return "object"
        if "enum" in schema and schema.get("type", "string") == "string":
            return "enum"
        if schema.get("format") == "binary":
            return "binary"
        return "scalar"

    def assign_names(self) -> None:
        by_key: dict[str, list[Named]] = {}
        for named in self.named.values():
            by_key.setdefault(named.key, []).append(named)
        taken: set[str] = set()
        for key, nameds in by_key.items():
            for named in nameds:
                clash = len(nameds) > 1 and not named.file.startswith("docs/definitions/")
                named.name = pascal(Path(named.file).stem) + key if clash else key
                if named.name in taken:
                    raise SchemaError(f"two schemas are named {named.name}")
                taken.add(named.name)

    # ---- references

    def resolve_ref(self, file: str, ref: str) -> tuple[str, list[str]]:
        target, _, pointer = ref.partition("#")
        if target:
            target_file = (ROOT / Path(file).parent / target).resolve()
            file = rel(target_file)
            if file not in self.docs:
                raise SchemaError(f"{ref}: no such file")
        parts = [p for p in pointer.split("/") if p]
        return file, parts

    def deref(self, file: str, node: dict) -> tuple[str, dict]:
        while "$ref" in node:
            file, parts = self.resolve_ref(file, node["$ref"])
            target = self.docs[file]
            for part in parts:
                target = target[part]
            node = target
        return file, node

    def named_of(self, file: str, ref: str) -> Named | None:
        target_file, parts = self.resolve_ref(file, ref)
        if len(parts) == 3 and parts[:2] == ["components", "schemas"]:
            return self.named[(target_file, parts[2])]
        return None

    # ---- types

    LIMIT_KEYS = {
        "minLength": "min_length",
        "maxLength": "max_length",
        "pattern": "pattern",
        "x-strip": "strip",
        "x-max-utf8-bytes": "max_utf8_bytes",
        "minimum": "minimum",
        "maximum": "maximum",
        "maxItems": "max_items",
    }

    def type_of(self, file: str, schema: dict, context: str) -> Type:
        if schema is None:
            return Type("any", nullable=True)
        base: Type | None = None
        if "$ref" in schema:
            base = self.type_of_ref(file, schema["$ref"], context)
        elif "allOf" in schema:
            if len(schema["allOf"]) != 1:
                raise SchemaError(f"{context}: allOf of more than one schema")
            only = schema["allOf"][0]
            base = self.type_of(file, only, context)
        if base is None:
            base = self.type_of_inline(file, schema, context)
        else:
            base = Type(**{**base.__dict__})
            extra_limits = {self.LIMIT_KEYS[k]: v for k, v in schema.items() if k in self.LIMIT_KEYS}
            if extra_limits:
                base.limits = {**base.limits, **extra_limits}
                base.scalar = None
        if schema.get("nullable"):
            base.nullable = True
        if "default" in schema:
            base.default = schema["default"]
            base.has_default = True
        if "x-cpp-id" in schema:
            base.cpp_id = schema["x-cpp-id"]
        self.note_id(base, context)
        return base

    def note_id(self, t: Type, context: str) -> None:
        if not t.cpp_id:
            return
        value = {"int": "std::int64_t", "string": "std::string"}.get(t.kind)
        if value is None:
            raise SchemaError(f"{context}: x-cpp-id on a {t.kind}")
        if self.ids.setdefault(t.cpp_id, value) != value:
            raise SchemaError(f"{context}: {t.cpp_id} is two types")

    def type_of_ref(self, file: str, ref: str, context: str) -> Type:
        named = self.named_of(file, ref)
        if named is None:
            target_file, node = self.deref(file, {"$ref": ref})
            return self.type_of(target_file, node, context)
        if named.kind == "object":
            return Type("struct", name=named.name)
        if named.kind == "enum":
            return Type("enum", name=named.name)
        if named.kind == "union":
            return Type("union", name=named.name)
        if named.kind == "binary":
            return Type("binary")
        inner = self.type_of_inline(named.file, named.schema, context)
        inner.scalar = named.name
        inner.cpp_id = named.schema.get("x-cpp-id")
        inner.nullable = bool(named.schema.get("nullable"))
        return inner

    def type_of_inline(self, file: str, schema: dict, context: str) -> Type:
        limits = {self.LIMIT_KEYS[k]: v for k, v in schema.items() if k in self.LIMIT_KEYS}
        kind = schema.get("type")
        nullable = bool(schema.get("nullable"))
        if "oneOf" in schema:
            alternatives = [self.type_of(file, alt, context) for alt in schema["oneOf"]]
            return Type("variant", alternatives=alternatives, nullable=nullable)
        if "enum" in schema and kind in (None, "string"):
            return Type("tag" if len(schema["enum"]) == 1 else "inline_enum", values=list(schema["enum"]), nullable=nullable)
        if kind == "integer":
            return Type("int", limits=limits, nullable=nullable, fmt=schema.get("format"))
        if kind == "number":
            return Type("float", limits=limits, nullable=nullable)
        if kind == "boolean":
            return Type("bool", nullable=nullable)
        if kind == "string":
            if schema.get("format") == "binary":
                return Type("binary")
            return Type("string", limits=limits, nullable=nullable, fmt=schema.get("format"))
        if kind == "array":
            return Type("array", items=self.type_of(file, schema.get("items"), context), limits=limits, nullable=nullable)
        if kind == "object" and "properties" not in schema:
            return Type("any", nullable=True)
        if kind is None and not schema.keys() - {"description", "nullable", "default"}:
            return Type("any", nullable=True)
        raise SchemaError(f"{context}: cannot express {schema}")

    # ---- components

    def build(self) -> None:
        for named in self.named.values():
            if named.kind == "union":
                disc = named.schema["discriminator"]["propertyName"]
                members = []
                mapping = named.schema["discriminator"].get("mapping") or {}
                by_ref = {}
                for value, ref in mapping.items():
                    member = self.named_of(named.file, ref)
                    by_ref[member.name] = value
                for alt in named.schema["oneOf"]:
                    member = self.named_of(named.file, alt["$ref"])
                    if member is None or member.kind != "object":
                        raise SchemaError(f"{named.name}: a member is not an object")
                    members.append(member.name)
                    if member.name not in by_ref:
                        raise SchemaError(f"{named.name}: {member.name} has no mapping")
                self.unions[named.name] = Union(named, disc, members, bool(named.schema.get("x-inbound")))
        tags = {}
        for union in self.unions.values():
            mapping = union.named.schema["discriminator"]["mapping"]
            for value, ref in mapping.items():
                member = self.named_of(union.named.file, ref)
                if member.name in tags and tags[member.name] != (union.discriminator, value):
                    raise SchemaError(f"{member.name}: two tags")
                tags[member.name] = (union.discriminator, value)
        for named in self.named.values():
            context = f"{named.file}#{named.key}"
            if named.kind == "enum":
                self.enums[named.name] = Enum(named.name, named.file, list(named.schema["enum"]))
            elif named.kind == "scalar":
                scalar = self.type_of_inline(named.file, named.schema, context)
                scalar.cpp_id = named.schema.get("x-cpp-id")
                self.note_id(scalar, context)
                self.scalars[named.name] = (named, scalar)
            elif named.kind == "object":
                if self.holds_binary(named):
                    continue
                struct = Struct(named, tag=tags.get(named.name))
                required = set(named.schema.get("required") or [])
                for prop, prop_schema in (named.schema.get("properties") or {}).items():
                    prop_type = self.type_of(named.file, prop_schema, f"{context}.{prop}")
                    if struct.tag and prop == struct.tag[0]:
                        if prop_type.kind != "tag" or prop_type.values != [struct.tag[1]]:
                            raise SchemaError(f"{context}.{prop}: the tag must be the one value {struct.tag[1]}")
                        continue
                    if prop_type.kind in ("tag", "inline_enum"):
                        enum_name = named.name + pascal(prop)
                        if enum_name in self.enums:
                            raise SchemaError(f"{enum_name} is defined twice")
                        self.enums[enum_name] = Enum(enum_name, named.file, prop_type.values)
                        prop_type = Type("enum", name=enum_name, nullable=prop_type.nullable,
                                         default=prop_type.default, has_default=prop_type.has_default)
                    struct.fields.append(Field(prop, prop_type, prop in required))
                one_of = named.schema.get("oneOf")
                if one_of:
                    if not all(set(alt) == {"required"} and len(alt["required"]) == 1 for alt in one_of):
                        raise SchemaError(f"{context}: an object's oneOf is only lists of one required property")
                    struct.exactly_one_of = [alt["required"][0] for alt in one_of]
                self.structs[named.name] = struct
        self.build_operations()
        self.mark_inbound()

    def holds_binary(self, named: Named) -> bool:
        for prop_schema in (named.schema.get("properties") or {}).values():
            if self.type_of(named.file, prop_schema, named.key).kind == "binary":
                return True
        return False

    # ---- operations

    def build_operations(self) -> None:
        for file, doc in self.docs.items():
            default_security = doc.get("security", [])
            for path, item in (doc.get("paths") or {}).items():
                for method in METHODS:
                    if method not in item:
                        continue
                    self.operations.append(self.operation(file, doc, path, method, item, item[method], default_security))
        self.name_operations()

    def operation(self, file: str, doc: dict, path: str, method: str, item: dict, op: dict, default_security: list) -> Operation:
        context = f"{file} {method.upper()} {path}"
        result = Operation(file, method, path)
        info = doc.get("info", {})
        if not isinstance(op.get("x-retry-safe", False), bool):
            raise SchemaError(f"{context}: x-retry-safe must be a boolean")
        result.service = info.get("x-service", "")
        result.retry_safe = method in ("get", "put", "delete") or (method == "post" and op.get("x-retry-safe", False))
        result.explicit_name = op.get("operationId", "")
        if result.explicit_name and not re.fullmatch(r"[a-z][a-z0-9_]*", result.explicit_name):
            raise SchemaError(f"{context}: operationId must be a snake_case identifier")
        schemes = ((doc.get("components") or {}).get("securitySchemes")) or {}
        security = op.get("security", default_security)
        responses = op.get("responses") or {}
        upgrade = "101" in {str(code) for code in responses}
        if len(security) > 1:
            raise SchemaError(f"{context}: alternative security requirements are not supported")
        names = {name for requirement in security for name in requirement}
        for name in names:
            scheme = schemes.get(name)
            if scheme is None:
                raise SchemaError(f"{context}: unknown security scheme {name}")
            bearer = scheme.get("type") == "http" and scheme.get("scheme") == "bearer"
            browser_socket_cookie = (
                upgrade and scheme.get("type") == "apiKey" and scheme.get("in") == "cookie"
                and re.fullmatch(r"[A-Za-z0-9_-]+", scheme.get("name", ""))
            )
            if not bearer and not browser_socket_cookie:
                raise SchemaError(f"{context}: unsupported security scheme {name}")
        result.anonymous = not names
        result.bearer = any(schemes[n].get("type") == "http" for n in names)
        params = list(item.get("parameters") or []) + list(op.get("parameters") or [])
        declared = {}
        for param in params:
            param_file, param = self.deref(file, param)
            if param.get("in") == "query":
                if param.get("required", False):
                    raise SchemaError(f"{context}: query parameters must be optional")
                kind = self.type_of(param_file, param["schema"], context)
                if kind.kind == "array" and (param.get("style", "form") != "form" or param.get("explode", True)):
                    raise SchemaError(f"{context}: query arrays need form/explode=false")
                scalar = kind.items if kind.kind == "array" else kind
                if scalar.kind not in ("string", "int", "enum", "bool"):
                    raise SchemaError(f"{context}: unsupported query type {scalar.kind}")
                if not upgrade and kind.kind == "array":
                    raise SchemaError(f"{context}: REST query parameters must be scalar")
                result.query.append(Field(param["name"], kind, param.get("required", False)))
                continue
            if param.get("in") != "path":
                raise SchemaError(f"{context}: only path and WebSocket query parameters are generated")
            declared[param["name"]] = self.type_of(param_file, param["schema"], context)
        for name in re.findall(r"\{([^}]+)\}", path):
            if name not in declared:
                raise SchemaError(f"{context}: {{{name}}} is not declared")
            if declared[name].kind not in ("int", "string"):
                raise SchemaError(f"{context}: {{{name}}} is neither an integer nor a string")
            result.params.append(Param(name, declared[name]))
        body = op.get("requestBody")
        if body:
            body_file, body = self.deref(file, body)
            content = body.get("content") or {}
            if "application/json" in content:
                result.body = "json"
                result.body_type = self.type_of(body_file, content["application/json"]["schema"], context)
            elif "multipart/form-data" in content:
                result.body = "multipart"
                _, upload = self.deref(body_file, content["multipart/form-data"]["schema"])
                result.multipart_fields = list(upload.get("properties", {}))
                if result.multipart_fields != ["file"]:
                    raise SchemaError(f"{context}: only a single file upload is supported")
            else:
                raise SchemaError(f"{context}: a body neither JSON nor multipart")
        codes = sorted(code for code in responses if str(code).startswith("2") or str(code) == "101")
        if not codes:
            raise SchemaError(f"{context}: no success")
        if str(codes[0]) == "101":
            result.websocket = True
            return result
        result.success_status = int(codes[0])
        reply_file, reply = self.deref(file, responses[codes[0]])
        content = reply.get("content") or {}
        if not content:
            result.reply_kind = "none"
        elif "application/json" in content:
            result.reply = self.type_of(reply_file, content["application/json"]["schema"], context)
        else:
            result.reply_kind = "binary"
        return result

    def name_operations(self) -> None:
        for op in self.operations:
            segments = [s.replace("-", "_") for s in op.path.split("/") if s and not s.startswith("{")]
            base = "_".join(segments) or "root"
            op.name = op.explicit_name or (base if op.method == "post" else f"{base}_{op.method}")
        by_name: dict[str, list[Operation]] = {}
        for op in self.operations:
            by_name.setdefault(op.name, []).append(op)
        for name, ops in by_name.items():
            if len(ops) < 2:
                continue
            if any(op.explicit_name for op in ops):
                raise SchemaError(f"two operations are named {name}")
            for op in ops:
                stem = snake(Path(op.file).stem)
                if not name.startswith(stem + "_") and name != stem:
                    op.name = f"{stem}_{name}"
        seen = set()
        for op in self.operations:
            if op.name in seen:
                raise SchemaError(f"two operations are named {op.name}")
            seen.add(op.name)

    # ---- direction

    def mark_inbound(self) -> None:
        roots: list[Type] = [op.body_type for op in self.operations if op.body_type is not None]
        roots += [Type("union", name=u.named.name) for u in self.unions.values() if u.inbound]
        seen: set[str] = set()

        def visit(t: Type) -> None:
            if t is None:
                return
            if t.kind == "array":
                visit(t.items)
            elif t.kind == "struct" and t.name not in seen:
                seen.add(t.name)
                self.structs[t.name].inbound = True
                for f in self.structs[t.name].fields:
                    visit(f.type)
            elif t.kind == "union" and t.name not in seen:
                seen.add(t.name)
                self.unions[t.name].inbound = True
                for member in self.unions[t.name].members:
                    visit(Type("struct", name=member))

        for root in roots:
            visit(root)

    # ---- order

    def ordered(self) -> list[str]:
        """Structs and unions, each after what it holds; ties keep the files' order."""
        order: list[str] = []
        state: dict[str, int] = {}
        nodes = [n.name for n in self.named.values() if n.name in self.structs or n.name in self.unions
                 or (n.name in self.scalars and self.scalars[n.name][1].kind == "variant")]

        def deps(name: str) -> list[str]:
            out = []
            if name in self.unions:
                return list(self.unions[name].members)

            def collect(t: Type) -> None:
                if t.scalar and t.scalar != name and self.scalars[t.scalar][1].kind == "variant":
                    out.append(t.scalar)
                elif t.kind == "array":
                    collect(t.items)
                elif t.kind == "variant":
                    for alt in t.alternatives:
                        collect(alt)
                elif t.kind in ("struct", "union"):
                    out.append(t.name)

            if name in self.scalars:
                collect(self.scalars[name][1])
            else:
                for f in self.structs[name].fields:
                    collect(f.type)
            return out

        def visit(name: str) -> None:
            if state.get(name) == 2:
                return
            if state.get(name) == 1:
                raise SchemaError(f"{name} holds itself")
            state[name] = 1
            for dep in deps(name):
                visit(dep)
            state[name] = 2
            order.append(name)

        for name in nodes:
            visit(name)
        return order

    def file_of(self, name: str) -> str:
        if name in self.structs:
            return self.structs[name].named.file
        if name in self.unions:
            return self.unions[name].named.file
        if name in self.enums:
            return self.enums[name].file
        return self.scalars[name][0].file


# --------------------------------------------------------------------------
# C++


def cpp_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cpp_enumerator(value: str) -> str:
    name = pascal(value)
    if not name or name[0].isdigit():
        name = "V" + name
    if name == "Unknown":
        raise SchemaError(f"an enum value '{value}' clashes with Unknown")
    return name


def cpp_field_name(name: str) -> str:
    if name in CPP_KEYWORDS or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
        raise SchemaError(f"'{name}' cannot be a C++ member")
    return name


def cpp_type(t: Type, ns: str = "") -> str:
    if t.cpp_id:
        return ns + t.cpp_id
    if t.kind == "int":
        return "std::int64_t"
    if t.kind == "string":
        return "std::string"
    if t.kind == "float":
        return "double"
    if t.kind == "bool":
        return "bool"
    if t.kind in ("struct", "enum", "union"):
        return ns + t.name
    if t.kind == "array":
        return f"std::vector<{cpp_type(t.items, ns)}>"
    if t.kind == "any":
        return "rfl::Generic"
    if t.kind == "variant":
        return "std::variant<" + ", ".join(cpp_type(a, ns) for a in t.alternatives) + ">"
    raise SchemaError(f"no C++ type for {t.kind}")


def cpp_field_type(f: Field) -> str:
    inner = cpp_type(f.type)
    nullable = f.type.nullable and f.type.kind != "any"
    if f.required:
        return f"{CPP_API}Nullable<{inner}>" if nullable else inner
    return f"std::optional<{CPP_API}Nullable<{inner}>>" if nullable else f"std::optional<{inner}>"


def cpp_initializer(f: Field) -> str:
    if f.required and not f.type.nullable and not f.type.cpp_id:
        if f.type.kind == "int":
            return " = 0"
        if f.type.kind == "bool":
            return " = false"
    # Every field starts empty, so a designated initializer may leave any out.
    return " { }"


def cpp_limits(t: Type) -> tuple[str, str] | None:
    limits = t.limits
    if not limits:
        return None
    if t.kind == "string":
        parts = []
        for key in ("min_length", "max_length", "max_utf8_bytes"):
            if key in limits:
                parts.append(f".{key} = {limits[key]}")
        if "pattern" in limits:
            parts.append(f".pattern = {cpp_string(limits['pattern'])}")
        if limits.get("strip"):
            parts.append(".strip = true")
        return f"{CPP_API}StringLimits", ", ".join(parts)
    if t.kind == "int":
        parts = [f".{key} = {limits[key]}" for key in ("minimum", "maximum") if key in limits]
        return f"{CPP_API}IntegerLimits", ", ".join(parts)
    if t.kind == "array":
        return f"{CPP_API}ArrayLimits", f".max_items = {limits['max_items']}"
    raise SchemaError(f"limits on a {t.kind}")


def cpp_default(t: Type, spec: Spec) -> tuple[str, str] | None:
    if not t.has_default:
        return None
    if t.kind == "enum":
        return t.name, f"{t.name}::{cpp_enumerator(str(t.default))}"
    if t.kind == "int":
        return "std::int64_t", str(int(t.default))
    if t.kind == "bool":
        return "bool", "true" if t.default else "false"
    if t.kind == "string":
        return "std::string_view", cpp_string(str(t.default))
    raise SchemaError(f"a default on a {t.kind}")


def type_uses_generic(spec: Spec, t: Type, seen: set[str] | None = None) -> bool:
    seen = seen if seen is not None else set()
    if t.kind == "any":
        return True
    if t.kind == "array":
        return type_uses_generic(spec, t.items, seen)
    if t.kind == "variant":
        return any(type_uses_generic(spec, alt, seen) for alt in t.alternatives)
    if t.kind in ("struct", "union"):
        return uses_generic(spec, t.name, seen)
    return False


def uses_generic(spec: Spec, name: str, seen: set[str] | None = None) -> bool:
    seen = seen if seen is not None else set()
    if name in seen:
        return False
    seen.add(name)
    if name in spec.unions:
        return any(uses_generic(spec, m, seen) for m in spec.unions[name].members)
    return any(type_uses_generic(spec, f.type, seen) for f in spec.structs[name].fields)


def cpp_schemas(spec: Spec) -> tuple[str, str]:
    h: list[str] = []
    h += ["#pragma once", "", f"// {BANNER}", ""]
    h += ['#include "api/gen_support.hpp"', '#include "utils/id.hpp"', ""]
    h += ["#include <rfl/Generic.hpp>", "#include <rfl/Literal.hpp>", ""]
    h += ["#include <array>", "#include <cstdint>", "#include <optional>", "#include <string>",
          "#include <string_view>", "#include <utility>", "#include <variant>", "#include <vector>", ""]
    h += ["namespace handlers {", ""]
    for name, value in sorted(spec.ids.items()):
        h.append(f"struct {name}Tag;")
        h.append(f"using {name} = driscord::Id<{name}Tag, {value}>;")
    h.append("")

    enum_names = list(spec.enums)
    for name in enum_names:
        enum = spec.enums[name]
        h.append(f"enum class {name} {{")
        h.append("    Unknown,")
        for value in enum.values:
            h.append(f"    {cpp_enumerator(value)},")
        h += ["};", ""]
    for name in enum_names:
        h.append(f"[[nodiscard]] std::string_view to_string({name} value);")
    h.append("")

    for name in spec.ordered():
        if name in spec.scalars:
            h += [f"using {name} = {cpp_type(spec.scalars[name][1])};", ""]
            continue
        if name in spec.unions:
            union = spec.unions[name]
            members = ", ".join(union.members)
            h.append(f"using {name} = std::variant<{members}>;")
            h.append("")
            continue
        struct = spec.structs[name]
        h.append(f"struct {name} {{")
        for f in struct.fields:
            h.append(f"    {cpp_field_type(f)} {cpp_field_name(f.name)}{cpp_initializer(f)};")
        if not uses_generic(spec, name):
            if struct.fields or struct.tag:
                h.append("")
            h.append(f"    bool operator==(const {name}&) const = default;")
        h += ["};", ""]

    limits: list[str] = []
    for name, (named, t) in spec.scalars.items():
        entry = cpp_limits(t)
        if entry:
            limits.append(f"inline constexpr {entry[0]} k{name} {{ {entry[1]} }};")
    for name in spec.ordered():
        struct = spec.structs.get(name)
        if not struct or not struct.inbound:
            continue
        for f in struct.fields:
            entry = cpp_limits(f.type)
            # Peer.id is the PeerId scalar: limits::kPeerId already says it.
            if entry and f.type.scalar != f"{name}{pascal(f.name)}":
                limits.append(f"inline constexpr {entry[0]} k{name}{pascal(f.name)} {{ {entry[1]} }};")
    check_unique(limits)
    h += ["namespace limits {", ""]
    h += ["    " + line for line in limits]
    h += ["", "}", ""]

    defaults: list[str] = []
    for name in spec.ordered():
        struct = spec.structs.get(name)
        if not struct:
            continue
        for f in struct.fields:
            entry = cpp_default(f.type, spec)
            if entry:
                defaults.append(f"inline constexpr {entry[0]} k{name}{pascal(f.name)} = {entry[1]};")
    check_unique(defaults)
    h += ["namespace defaults {", ""]
    h += ["    " + line for line in defaults]
    h += ["", "}", ""]

    h += ["}", ""]

    # A specialization goes beside its primary template.
    h += ["namespace driscord::api {", ""]
    for name in enum_names:
        enum = spec.enums[name]
        qualified = f"handlers::{name}"
        h.append("template <>")
        h.append(f"struct EnumNames<{qualified}> {{")
        h.append(f"    static constexpr std::string_view kSchema = {cpp_string(name)};")
        pairs = ", ".join(f"std::pair {{ {qualified}::{cpp_enumerator(v)}, std::string_view {{ {cpp_string(v)} }} }}" for v in enum.values)
        h.append(f"    static constexpr std::array kValues {{ {pairs} }};")
        h += ["};", ""]
    h += ["}", "", "namespace rfl {", ""]
    for name, struct in spec.structs.items():
        if not struct.tag:
            continue
        h += ["template <>", f"struct Reflector<handlers::{name}> {{", "    struct ReflType {",
              f"        rfl::Literal<{cpp_string(struct.tag[1])}> {cpp_field_name(struct.tag[0])} {{ }};"]
        for f in struct.fields:
            inner = cpp_type(f.type, "handlers::")
            if f.type.nullable and f.type.kind != "any":
                inner = f"{CPP_API}Nullable<{inner}>"
            if not f.required:
                inner = f"std::optional<{inner}>"
            h.append(f"        {inner} {f.name}{cpp_initializer(f)};")
        h += ["    };", f"    static handlers::{name} to(ReflType{' value' if struct.fields else ''})", "    {"]
        fields = ", ".join(f".{f.name} = std::move(value.{f.name})" for f in struct.fields)
        h += [f"        return {{ {fields} }};", "    }", f"    static ReflType from(const handlers::{name}&{' value' if struct.fields else ''})", "    {"]
        fields = ", ".join(f".{f.name} = value.{f.name}" for f in struct.fields)
        h += [f"        return {{ {fields} }};", "    }", "};", ""]
    h += ["}"]

    c: list[str] = [f"// {BANNER}", "", '#include "api/gen/schemas.hpp"', "", '#include "utils/log.hpp"', "",
                    "namespace handlers {", ""]
    for name in enum_names:
        enum = spec.enums[name]
        c.append(f"std::string_view to_string({name} value)")
        c.append("{")
        c.append("    switch (value) {")
        c.append(f"    case {name}::Unknown:")
        c.append('        return "unknown";')
        for v in enum.values:
            c.append(f"    case {name}::{cpp_enumerator(v)}:")
            c.append(f"        return {cpp_string(v)};")
        c.append("    }")
        c.append(f'    LOG_ERROR() << "API: no {name} " << static_cast<int>(value);')
        c.append('    return "unknown";')
        c += ["}", ""]
    c.append("}")
    return "\n".join(h) + "\n", "\n".join(c) + "\n"


def check_unique(lines: list[str]) -> None:
    names = [re.search(r" (k\w+) ", line).group(1) for line in lines]
    dupes = {n for n in names if names.count(n) > 1}
    if dupes:
        raise SchemaError(f"constants named twice: {sorted(dupes)}")


def cpp_reply(op: Operation) -> str:
    if op.reply_kind == "none":
        return "NoContent"
    if op.reply_kind == "binary":
        return "Binary"
    return cpp_type(op.reply, "handlers::")


def cpp_operations(spec: Spec) -> tuple[str, str]:
    ops = [op for op in spec.operations if not op.websocket]
    sockets = [op for op in spec.operations if op.websocket]
    known = set(spec.structs) | set(spec.enums) | set(spec.unions) | set(spec.scalars) | set(spec.ids)
    known.update(pascal(op.name.removesuffix("_get")) + "Query" for op in sockets)
    services = sorted({op.service for op in ops})
    if any(service not in ("rest", "internal", "telemetry") for service in services):
        raise SchemaError("every HTTP operation needs x-service: rest | internal | telemetry")
    for name in [*(pascal(op.name) for op in ops), *(pascal(s) + "Api" for s in services)]:
        if name in known:
            raise SchemaError(f"generated operation/service collides with schema: {name}")
        known.add(name)
    h = ["#pragma once", "", f"// {BANNER}", "",
         '#include "api/gen/schemas.hpp"', '#include "api/client.hpp"', '#include "api/response.hpp"',
         "", "namespace handlers {", ""]
    for op in sockets:
        name = pascal(op.name.removesuffix('_get'))
        h.append(f"inline constexpr std::string_view k{name}Path = {cpp_string(op.path)};")
        h.append(f"inline constexpr std::string_view k{name}OperationId = {cpp_string(op.name)};")
        h.append(f"struct {name}Query {{")
        for p in op.query:
            h.append(f"    std::optional<{cpp_type(p.type)}> {cpp_field_name(p.name)} {{ }};")
        h.append(f"    bool operator==(const {name}Query&) const = default;")
        h.append("};")
        parameters = cpp_parameters(op)
        h.append(f"[[nodiscard]] std::string {op.name}({parameters + ', ' if parameters else ''}const {name}Query& query = {{ }});")
        h.append(f"[[nodiscard]] {name}Query read_{op.name}_query(std::string_view target);")
        for p in op.params:
            h.append(f"[[nodiscard]] std::optional<{cpp_type(p.type)}> read_{op.name}_{p.name}(std::string_view target);")
    for op in ops:
        name = pascal(op.name)
        fields = [(p.name, cpp_type(p.type)) for p in op.params]
        if op.body == "json":
            fields.append(("body", cpp_type(op.body_type)))
        elif op.body == "multipart":
            fields.append(("file", CPP_API + "File"))
        fields.extend((p.name, f"std::optional<{cpp_type(p.type)}>") for p in op.query)
        reserved = {"Reply", "kMethod", "kPath", "kOperationId", "kAuth", "kSuccessStatus", "kRetrySafe"}
        names = [cpp_field_name(f) for f, _ in fields]
        if len(set(names)) != len(names) or any(f in reserved | {name} for f in names):
            raise SchemaError(f"{op.name}: operation field collides with another field or trait")
        h += [f"struct {name} {{", *[f"    {t} {cpp_field_name(f)} {{ }};" for f, t in fields]]
        reply = cpp_reply(op)
        if reply in ("NoContent", "Binary"):
            reply = CPP_API + reply
        auth = "Anonymous" if op.anonymous else "Bearer"
        comparable = op.body != "json" or not type_uses_generic(spec, op.body_type)
        h += [f"    using Reply = {reply};",
              f"    static constexpr std::string_view kOperationId = {cpp_string(op.name)};",
              f"    static constexpr {CPP_API}Method kMethod = {CPP_API}Method::{op.method.capitalize()};",
              f"    static constexpr std::string_view kPath = {cpp_string(op.path)};",
              f"    static constexpr {CPP_API}Auth kAuth = {CPP_API}Auth::{auth};",
              f"    static constexpr int kSuccessStatus = {op.success_status};",
              f"    static constexpr bool kRetrySafe = {'true' if op.retry_safe else 'false'};",
              *([f"    bool operator==(const {name}&) const = default;"] if comparable else []), "};",
              f"[[nodiscard]] {CPP_API}Request encode(const {name}& op);",
              f"[[nodiscard]] std::optional<{name}> decode_{op.name}(const {CPP_API}Request& request);",
              f"inline std::optional<{name}> decode(const {CPP_API}Request& request, std::type_identity<{name}>) {{ return decode_{op.name}(request); }}", ""]
    for service in services:
        name = pascal(service)
        group = [op for op in ops if op.service == service]
        h += [f"class {name}Api {{", "public:", f"    explicit {name}Api({CPP_API}Client& client) : client_(client) {{ }}"]
        for op in group:
            h += [f"    void {op.name}(const {pascal(op.name)}& op, {CPP_API}Done<{pascal(op.name)}> done, {CPP_API}SendOptions options = {{ }})",
                  "    { driscord::api::call(client_, op, std::move(done), std::move(options)); }"]
        h += ["private:", f"    {CPP_API}Client& client_;", "};", ""]
    h += ["}", ""]
    c = [f"// {BANNER}", "", '#include "api/gen/operations.hpp"', '#include "utils/url.hpp"',
         '#include "api/query.hpp"', "", "namespace handlers {", ""]
    for op in sockets:
        name = pascal(op.name.removesuffix('_get'))
        parameters = cpp_parameters(op)
        c += [f"std::string {op.name}({parameters + ', ' if parameters else ''}const {name}Query&{' query' if op.query else ''})", "{",
              f"    std::string target = {cpp_path(op)};"]
        for p in op.query:
            c += [f"    if (query.{cpp_field_name(p.name)}) {{",
                  f"        {CPP_API}append_query(target, {cpp_string(p.name)}, *query.{cpp_field_name(p.name)});", "    }"]
        c += ["    return target;", "}", "", f"{name}Query read_{op.name}_query(std::string_view{' target' if op.query else ''})", "{", "    return {"]
        for p in op.query:
            c.append(f"        .{cpp_field_name(p.name)} = {CPP_API}query_value<{cpp_type(p.type)}>(target, {cpp_string(p.name)}),")
        c += ["    };", "}", ""]
        for p in op.params:
            c += [f"std::optional<{cpp_type(p.type)}> read_{op.name}_{p.name}(std::string_view target)", "{",
                  f"    const auto value = {CPP_API}path_value(target, k{name}Path, {cpp_string(p.name)});",
                  f"    return value ? {CPP_API}query_scalar<{cpp_type(p.type)}>(*value) : std::nullopt;", "}", ""]
    for op in ops:
        name = pascal(op.name)
        c += [f"{CPP_API}Request encode(const {name}& op)", "{"]
        if not op.params and not op.body:
            c.append("    (void)op;")
        body = f"{CPP_API}write(op.body)" if op.body == "json" else "{ }"
        c.append(f"    std::string target = {cpp_path(op, 'op.')};")
        for p in op.query:
            field = cpp_field_name(p.name)
            c += [f"    if (op.{field}) {{",
                  f"        {CPP_API}append_query(target, {cpp_string(p.name)}, *op.{field});", "    }"]
        if op.body == "multipart":
            c += ["    auto file = op.file;", f"    file.field_name = {cpp_string(op.multipart_fields[0])};"]
        upload = ", .file = std::move(file)" if op.body == "multipart" else ""
        c += [f"    return {{ .method = {name}::kMethod, .path = std::move(target), .body = {body},",
              f"        .auth = {name}::kAuth{upload}, .retry_safe = {name}::kRetrySafe }};", "}", "",
              f"std::optional<{name}> decode_{op.name}(const {CPP_API}Request& request)", "{",
              f"    if (request.method != {name}::kMethod || !{CPP_API}match_path(request.path, {name}::kPath)) return std::nullopt;"]
        args = []
        for p in op.params:
            field_name = cpp_field_name(p.name)
            variable = "value_" + field_name
            c += [f"    const auto raw_{field_name} = {CPP_API}match_path(request.path, {name}::kPath, {cpp_string(p.name)});",
                  f"    const auto {variable} = raw_{field_name} ? {CPP_API}query_scalar<{cpp_type(p.type)}>(utils::percent_decoded(*raw_{field_name})) : std::nullopt;",
                  f"    if (!{variable}) return std::nullopt;"]
            value = variable + "->value" if p.type.cpp_id else "*" + variable
            for bound, sign in (("minimum", "<"), ("maximum", ">")):
                if bound in p.type.limits:
                    c.append(f"    if ({value} {sign} {p.type.limits[bound]}) return std::nullopt;")
            args.append(f".{field_name} = *{variable}")
        if op.body == "json":
            c += [f"    const auto body = {CPP_API}parse<{cpp_type(op.body_type)}>(request.body);",
                  "    if (!body) return std::nullopt;"]
            args.append(".body = *body")
        elif op.body == "multipart":
            c += [f"    if (!request.file || request.file->field_name != {cpp_string(op.multipart_fields[0])}) return std::nullopt;",
                  "    auto file = *request.file;", "    file.field_name.clear();"]
            args.append(".file = std::move(file)")
        for p in op.query:
            field_name = cpp_field_name(p.name)
            variable = "value_" + field_name
            c += [f"    const auto raw_{field_name} = {CPP_API}query_parameter(request.path, {cpp_string(p.name)});",
                  f"    const auto {variable} = raw_{field_name} ? {CPP_API}query_value<{cpp_type(p.type)}>(request.path, {cpp_string(p.name)}) : std::nullopt;",
                  f"    if (raw_{field_name} && !{variable}) return std::nullopt;"]
            args.append(f".{field_name} = {variable}")
        c += [f"    return {name} {{ {', '.join(args)} }};", "}", ""]
    c += ["}", ""]
    return "\n".join(h), "\n".join(c)


def cpp_parameters(op: Operation) -> str:
    params = []
    for p in op.params:
        if p.type.cpp_id:
            params.append(f"{p.type.cpp_id} {p.name}")
        else:
            params.append(("std::int64_t " if p.type.kind == "int" else "std::string_view ") + p.name)
    if op.body == "json":
        params.append(f"const {cpp_type(op.body_type)}& body")
    elif op.body == "multipart":
        params.append(f"{CPP_API}File file")
    return ", ".join(params)


def cpp_path(op: Operation, prefix: str = "") -> str:
    pieces = re.split(r"(\{[^}]+\})", op.path)
    kinds = {p.name: p.type.kind for p in op.params}
    values = {p.name: (prefix + cpp_field_name(p.name) if prefix else p.name)
              + (".value" if p.type.cpp_id else "") for p in op.params}
    parts = []
    for piece in pieces:
        if not piece:
            continue
        if piece.startswith("{"):
            name = piece[1:-1]
            value = values[name]
            parts.append(f"std::to_string({value})" if kinds[name] == "int" else f"utils::percent_encoded({value})")
        else:
            parts.append(cpp_string(piece))
    if len(parts) == 1:
        return parts[0]
    return " + ".join(parts)


# --------------------------------------------------------------------------


GO_INITIALISMS = {"API", "CPU", "HTTP", "HTTPS", "ID", "IP", "JSON", "JWT", "RTC", "SID", "SQL", "TCP", "UDP", "URI", "URL", "UTF8", "UUID", "WS"}


def go_name(text: str) -> str:
    parts = re.findall(r"[A-Z]+(?=[A-Z][a-z]|\b)|[A-Z]?[a-z]+|[0-9]+", text.replace("_", " "))
    def convert(part: str) -> str:
        upper = part.upper()
        if upper in GO_INITIALISMS:
            return upper
        if upper.endswith("S") and upper[:-1] in GO_INITIALISMS:
            return upper[:-1] + "s"
        return part[:1].upper() + part[1:]

    name = "".join(convert(p) for p in parts)
    if not name or name[0].isdigit():
        name = "V" + name
    return name


GO_BASE = r'''type FieldState uint8

const (
    FieldAbsent FieldState = iota
    FieldNull
    FieldValue
)

// Field preserves the three JSON states used by PATCH requests.
type Field[T any] struct {
    Value T
    State FieldState
}

func (f Field[T]) MarshalJSON() ([]byte, error) {
    switch f.State {
    case FieldAbsent, FieldNull: return []byte("null"), nil
    case FieldValue: return json.Marshal(f.Value)
    }
    return nil, ValidationErrors{{"", "value_error", "Invalid field state"}}
}

func (f *Field[T]) UnmarshalJSON(data []byte) error {
    var value Field[T]
    value.State = FieldValue
    if bytes.Equal(bytes.TrimSpace(data), []byte("null")) {
        value.State = FieldNull
    } else {
        if err := json.Unmarshal(data, &value.Value); err != nil { return err }
    }
    *f = value
    return nil
}

// FieldIssue describes a schema failure without recording the supplied value.
type FieldIssue struct {
    Field string
    Type string
    Message string
}

type ValidationErrors []FieldIssue

func (e ValidationErrors) Error() string { return "request does not match its schema" }

func appendIssues(issues ValidationErrors, field string, err error) ValidationErrors {
    if nested, ok := err.(ValidationErrors); ok {
        for _, issue := range nested {
            if issue.Field != "" { issue.Field = field + "." + issue.Field } else { issue.Field = field }
            issues = append(issues, issue)
        }
    } else if err != nil {
        issues = append(issues, FieldIssue{field, "value_error", "Invalid value"})
    }
    return issues
}

func decodeObject(data []byte, allowed, required, nullable []string, forbid bool) (map[string]json.RawMessage, error) {
    decoder := json.NewDecoder(bytes.NewReader(data))
    token, err := decoder.Token()
    if err != nil || token != json.Delim('{') {
        return nil, ValidationErrors{{"", "model_attributes_type", "Input should be a valid object"}}
    }
    values := make(map[string]json.RawMessage)
    for decoder.More() {
        token, err = decoder.Token()
        if err != nil { return nil, err }
        name, ok := token.(string)
        if !ok { return nil, ValidationErrors{{"", "json_invalid", "Invalid JSON"}} }
        if _, duplicate := values[name]; duplicate {
            return nil, ValidationErrors{{name, "json_invalid", "Duplicate property"}}
        }
        var raw json.RawMessage
        if err = decoder.Decode(&raw); err != nil { return nil, err }
        values[name] = raw
    }
    if _, err = decoder.Token(); err != nil { return nil, err }
    var trailing any
    if err = decoder.Decode(&trailing); err != io.EOF {
        return nil, ValidationErrors{{"", "json_invalid", "Invalid JSON"}}
    }
    var issues ValidationErrors
    for _, name := range required {
        if _, ok := values[name]; !ok { issues = append(issues, FieldIssue{name, "missing", "Field required"}) }
    }
    names := make([]string, 0, len(values))
    for name := range values { names = append(names, name) }
    sort.Strings(names)
    for _, name := range names {
        if !slices.Contains(allowed, name) {
            if forbid { issues = append(issues, FieldIssue{name, "extra_forbidden", "Extra inputs are not permitted"}) }
        } else if bytes.Equal(bytes.TrimSpace(values[name]), []byte("null")) && !slices.Contains(nullable, name) {
            issues = append(issues, FieldIssue{name, "none_not_allowed", "Input should not be null"})
        }
    }
    if len(issues) != 0 { return nil, issues }
    return values, nil
}

func checkPattern(pattern, value string) bool {
    expression, err := regexp.Compile(pattern)
    return err == nil && expression.MatchString(value)
}

func stripString(value string) string {
    return strings.TrimFunc(value, func(r rune) bool { return unicode.IsSpace(r) || (r >= '\x1c' && r <= '\x1f') })
}

func stringLength(value string) int { return utf8.RuneCountInString(value) }

type jsonShape struct {
    Nullable bool
    Item *jsonShape
}

func checkJSONNulls(data []byte, shape jsonShape) bool {
    if bytes.Equal(bytes.TrimSpace(data), []byte("null")) { return shape.Nullable }
    if shape.Item == nil { return true }
    var values []json.RawMessage
    if err := json.Unmarshal(data, &values); err != nil { return false }
    for _, value := range values {
        if !checkJSONNulls(value, *shape.Item) { return false }
    }
    return true
}
'''


class GoModule:
    def __init__(self, spec: Spec) -> None:
        self.spec = spec
        self.variants: dict[str, Type] = {}
        self.uses_time = False

    def type(self, t: Type, context: str, nullable: bool = True) -> str:
        if t.scalar:
            result = go_name(t.scalar)
        elif t.kind in ("struct", "enum", "union"):
            if self.spec.file_of(t.name) in self.spec.cpp_only:
                raise SchemaError(f"{context}: Go field references a C++-only type")
            result = go_name(t.name)
        elif t.kind == "variant":
            result = go_name(context)
            previous = self.variants.setdefault(result, t)
            if previous != t:
                raise SchemaError(f"{context}: two Go variants are named {result}")
        elif t.kind == "string" and t.fmt == "date-time":
            self.uses_time = True
            result = "time.Time"
        elif t.kind == "array":
            result = "[]" + self.type(t.items, context + "Item")
        else:
            result = {"int": "int64", "float": "float64", "bool": "bool", "string": "string", "any": "json.RawMessage"}.get(t.kind)
            if result is None:
                raise SchemaError(f"{context}: no Go type for {t.kind}")
        if nullable and t.nullable and t.kind != "any":
            result = "*" + result
        return result


def go_strings(values: list[str]) -> str:
    return "[]string{" + ", ".join(json.dumps(v) for v in values) + "}"


def go_shape(t: Type) -> str:
    fields = ["Nullable: " + str(t.nullable).lower()]
    if t.kind == "array":
        fields.append("Item: &" + go_shape(t.items))
    return "jsonShape{" + ", ".join(fields) + "}"


def go_error_type(t: Type) -> tuple[str, str]:
    return {"int": ("int_type", "Input should be a valid integer"),
            "float": ("float_type", "Input should be a valid number"),
            "bool": ("bool_type", "Input should be a valid boolean"),
            "string": ("string_type", "Input should be a valid string"),
            "array": ("list_type", "Input should be a valid array")}.get(t.kind, ("value_error", "Invalid value"))


def go_validation(mod: GoModule, t: Type, value: str, field_name: str, depth: int = 0) -> list[str]:
    lines: list[str] = []
    name = json.dumps(field_name)

    def issue(condition: str, kind: str, message: str) -> None:
        lines.append(f"if {condition} {{ issues = append(issues, FieldIssue{{{name}, {json.dumps(kind)}, {json.dumps(message)}}}) }}")

    if t.kind == "string" and t.fmt != "date-time":
        if t.limits.get("strip"):
            lines.append(f"{value} = stripString({value})")
        if "min_length" in t.limits:
            limit = t.limits["min_length"]
            issue(f"stringLength({value}) < {limit}", "string_too_short", f"String should have at least {limit} characters")
        if "max_length" in t.limits:
            limit = t.limits["max_length"]
            issue(f"stringLength({value}) > {limit}", "string_too_long", f"String should have at most {limit} characters")
        if "max_utf8_bytes" in t.limits:
            limit = t.limits["max_utf8_bytes"]
            issue(f"len({value}) > {limit}", "value_error", f"must be at most {limit} UTF-8 bytes")
        if "pattern" in t.limits:
            issue(f"!checkPattern({json.dumps(t.limits['pattern'])}, {value})", "string_pattern_mismatch", "String should match the required pattern")
    elif t.kind in ("int", "float"):
        if "minimum" in t.limits:
            issue(f"{value} < {t.limits['minimum']}", "greater_than_equal", f"Input should be greater than or equal to {t.limits['minimum']}")
        if "maximum" in t.limits:
            issue(f"{value} > {t.limits['maximum']}", "less_than_equal", f"Input should be less than or equal to {t.limits['maximum']}")
    elif t.kind in ("struct", "union", "variant"):
        lines.append(f"issues = appendIssues(issues, {name}, {value}.Validate())")
    elif t.kind == "enum":
        issue(f"!{value}.valid()", "enum", "Input should be one of the allowed values")
    elif t.kind == "array":
        if "max_items" in t.limits:
            issue(f"len({value}) > {t.limits['max_items']}", "too_long", f"List should have at most {t.limits['max_items']} items")
        item = f"item{depth}"
        item_type = Type(**{**t.items.__dict__, "nullable": False})
        inner = go_validation(mod, item_type, f"{value}[{item}]", field_name, depth + 1)
        if inner:
            lines.append(f"for {item} := range {value} {{")
            if t.items.nullable and t.items.kind != "any":
                lines.append(f"if {value}[{item}] != nil {{")
                inner = go_validation(mod, item_type, f"(*{value}[{item}])", field_name, depth + 1)
            lines += inner
            if t.items.nullable and t.items.kind != "any":
                lines.append("}")
            lines.append("}")
    return lines


def go_struct(mod: GoModule, struct: Struct) -> str:
    name = go_name(struct.named.name)
    fields = {go_name(f.name): f for f in struct.fields}
    if len(fields) != len(struct.fields) or any(n in ("Validate", "MarshalJSON", "UnmarshalJSON") for n in fields):
        raise SchemaError(f"{struct.named.name}: Go field names collide")
    lines = [f"type {name} struct {{"]
    if struct.tag:
        lines.append(f"{go_name(struct.tag[0])} string `json:{json.dumps(struct.tag[0])}`")
    for field_name, f in fields.items():
        inner = mod.type(f.type, struct.named.name + go_name(f.name), nullable=f.required)
        if not f.required:
            inner = "Field[" + inner + "]"
        lines.append(f"{field_name} {inner} `json:{json.dumps(f.name)}`")
    lines += ["}", "", f"func (v {name}) MarshalJSON() ([]byte, error) {{", "values := make(map[string]any)"]
    if struct.tag:
        lines.append(f"values[{json.dumps(struct.tag[0])}] = {json.dumps(struct.tag[1])}")
    for field_name, f in fields.items():
        value = "v." + field_name
        if f.required:
            if f.type.kind == "array" and not f.type.nullable:
                inner = mod.type(f.type, struct.named.name + go_name(f.name), nullable=False)
                lines.append(f"if {value} == nil {{ values[{json.dumps(f.name)}] = {inner}{{}} }} else {{ values[{json.dumps(f.name)}] = {value} }}")
            else:
                lines.append(f"values[{json.dumps(f.name)}] = {value}")
        else:
            lines.append(f"if {value}.State > FieldValue {{ return nil, ValidationErrors{{{{{json.dumps(f.name)}, \"value_error\", \"Invalid field state\"}}}} }}")
            if f.type.kind == "array":
                inner = mod.type(f.type, struct.named.name + go_name(f.name), nullable=False)
                lines.append(f"if {value}.State != FieldAbsent {{ if {value}.State == FieldNull {{ values[{json.dumps(f.name)}] = nil }} else if {value}.Value == nil {{ values[{json.dumps(f.name)}] = {inner}{{}} }} else {{ values[{json.dumps(f.name)}] = {value}.Value }} }}")
            else:
                lines.append(f"if {value}.State != FieldAbsent {{ values[{json.dumps(f.name)}] = {value} }}")
    lines += ["return json.Marshal(values)", "}", "", f"func (v *{name}) UnmarshalJSON(data []byte) error {{"]
    names = [f.name for f in struct.fields] + ([struct.tag[0]] if struct.tag else [])
    required = [f.name for f in struct.fields if f.required] + ([struct.tag[0]] if struct.tag else [])
    nullable = [f.name for f in struct.fields if f.type.nullable]
    forbid = struct.inbound or struct.named.schema.get("additionalProperties") is False
    lines += [f"values, err := decodeObject(data, {go_strings(names)}, {go_strings(required)}, {go_strings(nullable)}, {str(forbid).lower()})", "if err != nil { return err }", f"var value {name}"]
    if struct.tag:
        prop, tag = struct.tag
        lines += [f"if err := json.Unmarshal(values[{json.dumps(prop)}], &value.{go_name(prop)}); err != nil || value.{go_name(prop)} != {json.dumps(tag)} {{",
                  f"return ValidationErrors{{{{{json.dumps(prop)}, \"literal_error\", \"Input should match the discriminator\"}}}}", "}"]
    for field_name, f in fields.items():
        if f.type.has_default and not f.required and f.type.default is not None:
            default = json.dumps(json.dumps(f.type.default))
            lines.append(f"if err := json.Unmarshal([]byte({default}), &value.{field_name}.Value); err != nil {{ return err }}")
        kind, message = go_error_type(f.type)
        lines += [f"if raw, ok := values[{json.dumps(f.name)}]; ok {{"]
        if f.type.kind == "array":
            lines += [f"if !checkJSONNulls(raw, {go_shape(f.type)}) {{",
                      "return ValidationErrors{{" + ", ".join(map(json.dumps, (f.name, kind, message))) + "}}", "}"]
        lines += [f"if err := json.Unmarshal(raw, &value.{field_name}); err != nil {{",
                  "return ValidationErrors{{" + ", ".join(map(json.dumps, (f.name, kind, message))) + "}}", "}", "}"]
    lines += ["*v = value", "return nil", "}", "", f"func (v *{name}) Validate() error {{", "var issues ValidationErrors"]
    if struct.tag:
        prop, tag = struct.tag
        lines.append(f"if v.{go_name(prop)} != \"\" && v.{go_name(prop)} != {json.dumps(tag)} {{ issues = append(issues, FieldIssue{{{json.dumps(prop)}, \"literal_error\", \"Input should match the discriminator\"}}) }}")
    for field_name, f in fields.items():
        value = "v." + field_name
        inner = Type(**{**f.type.__dict__, "nullable": False})
        checks = go_validation(mod, inner, value if f.required else value + ".Value", f.name)
        if not f.required:
            lines.append(f"if {value}.State > FieldValue {{ issues = append(issues, FieldIssue{{{json.dumps(f.name)}, \"value_error\", \"Invalid field state\"}}) }}")
            lines.append(f"if {value}.State != FieldAbsent {{")
            if not f.type.nullable:
                kind, message = go_error_type(f.type)
                lines.append(f"if {value}.State == FieldNull {{ issues = append(issues, FieldIssue{{{json.dumps(f.name)}, {json.dumps(kind)}, {json.dumps(message)}}}) }} else if {value}.State == FieldValue {{")
            else:
                lines.append(f"if {value}.State == FieldValue {{")
        elif f.type.nullable and f.type.kind != "any":
            lines.append(f"if {value} != nil {{")
            checks = go_validation(mod, inner, f"(*{value})", f.name)
        lines += checks
        if not f.required:
            lines += ["}", "}"]
        elif f.type.nullable and f.type.kind != "any":
            lines.append("}")
    if struct.exactly_one_of:
        lines.append("given := 0")
        for field_name in struct.exactly_one_of:
            lines.append(f"if v.{go_name(field_name)}.State != FieldAbsent {{ given++ }}")
        lines.append(f"if given != 1 {{ issues = append(issues, FieldIssue{{\"\", \"value_error\", {json.dumps('exactly one of ' + ', '.join(struct.exactly_one_of))}}}) }}")
    lines += ["if len(issues) != 0 { return issues }", "return nil", "}", ""]
    return "\n".join(lines)


def go_enum(enum: Enum) -> str:
    name = go_name(enum.name)
    names = [name + go_name(value) for value in enum.values]
    if len(set(names)) != len(names):
        raise SchemaError(f"{enum.name}: Go enum names collide")
    lines = [f"type {name} string", "", "const ("]
    lines += [f"{member} {name} = {json.dumps(value)}" for member, value in zip(names, enum.values)]
    lines += [")", "", f"func (v {name}) valid() bool {{", "switch v {", "case " + ", ".join(names) + ": return true", "}", "return false", "}", "", f"func (v *{name}) UnmarshalJSON(data []byte) error {{", "var raw string", f"if err := json.Unmarshal(data, &raw); err != nil {{ return ValidationErrors{{{{\"\", \"enum\", \"Input should be one of the allowed values\"}}}} }}", f"value := {name}(raw)", "if !value.valid() { return ValidationErrors{{\"\", \"enum\", \"Input should be one of the allowed values\"}} }", "*v = value", "return nil", "}", ""]
    return "\n".join(lines)


def go_union(mod: GoModule, name: str, members: list[str], discriminator: str | None = None, allow_null: bool = False) -> str:
    lines = [f"type {name}Value interface {{ is{name}() }}", "", f"type {name} struct {{ Value {name}Value }}", ""]
    lines += [f"func ({member}) is{name}() {{}}" for member in members]
    lines += ["", f"func (v {name}) MarshalJSON() ([]byte, error) {{", "if v.Value == nil { return nil, ValidationErrors{{\"\", \"value_error\", \"A union value is required\"}} }", "return json.Marshal(v.Value)", "}", "", f"func (v *{name}) UnmarshalJSON(data []byte) error {{"]
    if discriminator:
        lines += ["var tag map[string]json.RawMessage", "if err := json.Unmarshal(data, &tag); err != nil { return err }", "var kind string", f"if err := json.Unmarshal(tag[{json.dumps(discriminator)}], &kind); err != nil {{ return ValidationErrors{{{{{json.dumps(discriminator)}, \"union_tag_not_found\", \"A discriminator is required\"}}}} }}", "switch kind {"]
        for member in members:
            tag = mod.spec.structs[next(n for n in mod.spec.structs if go_name(n) == member)].tag[1]
            lines += [f"case {json.dumps(tag)}:", f"var value {member}", "if err := json.Unmarshal(data, &value); err != nil { return err }", "v.Value = value", "return nil"]
        lines += ["}", f"return ValidationErrors{{{{{json.dumps(discriminator)}, \"union_tag_invalid\", \"Unknown discriminator\"}}}}"]
    else:
        if not allow_null:
            lines.append('if bytes.Equal(bytes.TrimSpace(data), []byte("null")) { return ValidationErrors{{"", "value_error", "A union value is required"}} }')
        for member in members:
            lines += ["{", f"var value {member}", "if err := json.Unmarshal(data, &value); err == nil && value.Validate() == nil { v.Value = value; return nil }", "}"]
        lines.append('return ValidationErrors{{"", "value_error", "Input should match one of the allowed types"}}')
    lines += ["}", "", f"func (v *{name}) Validate() error {{", "switch value := v.Value.(type) {"]
    for member in members:
        lines.append(f"case {member}: err := value.Validate(); v.Value = value; return err")
        lines.append(f"case *{member}: if value != nil {{ return value.Validate() }}")
    lines += ["}", 'return ValidationErrors{{"", "value_error", "A union value is required"}}', "}", ""]
    return "\n".join(lines)


def go_file(spec: Spec) -> str:
    mod = GoModule(spec)
    bodies: list[str] = []
    reserved = {"Field", "FieldState", "FieldAbsent", "FieldNull", "FieldValue", "FieldIssue", "ValidationErrors",
                "Operation", "Operations"}
    seen = set(reserved)
    for name in [*spec.scalars, *spec.enums, *spec.structs, *spec.unions]:
        if spec.file_of(name) in spec.cpp_only or (name in spec.scalars and spec.scalars[name][1].kind == "binary"):
            continue
        converted = go_name(name)
        if converted in seen:
            raise SchemaError(f"{name}: Go type names collide at {converted}")
        seen.add(converted)
    for name, (named, t) in spec.scalars.items():
        if named.file in spec.cpp_only or t.kind == "binary":
            continue
        if t.kind == "variant":
            mod.variants[go_name(name)] = t
        else:
            bodies.append(f"type {go_name(name)} = {mod.type(t, name, nullable=False)}\n")
    bodies += [go_enum(enum) for enum in spec.enums.values() if enum.file not in spec.cpp_only]
    bodies += [go_struct(mod, struct) for struct in spec.structs.values() if struct.named.file not in spec.cpp_only]
    bodies += [go_union(mod, go_name(name), [go_name(member) for member in union.members], union.discriminator)
               for name, union in spec.unions.items() if union.named.file not in spec.cpp_only]
    done: set[str] = set()
    while pending := [(name, t) for name, t in mod.variants.items() if name not in done]:
        for name, t in pending:
            if name in seen and name not in [go_name(n) for n in spec.scalars]:
                raise SchemaError(f"{name}: Go variant name collides")
            seen.add(name)
            done.add(name)
            members = []
            for index, alternative in enumerate(t.alternatives):
                member = f"{name}Alternative{index + 1}"
                if member in seen:
                    raise SchemaError(f"{member}: Go variant member name collides")
                seen.add(member)
                members.append(member)
                inner = mod.type(alternative, member)
                lines = [f"type {member} struct {{ Value {inner} }}", "", f"func (v {member}) MarshalJSON() ([]byte, error) {{ return json.Marshal(v.Value) }}", "", f"func (v *{member}) UnmarshalJSON(data []byte) error {{", f"if !checkJSONNulls(data, {go_shape(alternative)}) {{ return ValidationErrors{{{{\"\", \"value_error\", \"Input should match the allowed type\"}}}} }}", f"var value {inner}", "if err := json.Unmarshal(data, &value); err != nil { return err }", "v.Value = value", "return nil", "}", "", f"func (v *{member}) Validate() error {{", "var issues ValidationErrors"]
                checks = go_validation(mod, alternative, "v.Value", "")
                if alternative.nullable and alternative.kind != "any":
                    lines.append("if v.Value != nil {")
                    checks = go_validation(mod, Type(**{**alternative.__dict__, "nullable": False}), "(*v.Value)", "")
                lines += checks
                if alternative.nullable and alternative.kind != "any":
                    lines.append("}")
                lines += ["if len(issues) != 0 { return issues }", "return nil", "}", ""]
                bodies.append("\n".join(lines))
            bodies.append(go_union(mod, name, members, allow_null=any(a.nullable for a in t.alternatives)))
    # The server checks its route table against the whole contract.
    rows = [f"{{{json.dumps(op.name)}, {json.dumps(op.method.upper())}, {json.dumps(op.path)}, {json.dumps(op.service)}}},"
            for op in sorted(spec.operations, key=lambda op: op.name)]
    bodies.append("\n".join(["// Operation is one operationId of the contract.", "type Operation struct{ ID, Method, Path, Service string }", "",
                             "// Operations lists the contract in operationId order.", "var Operations = []Operation{", *rows, "}", ""]))
    imports = ["bytes", "encoding/json", "io", "regexp", "slices", "sort", "strings", "unicode", "unicode/utf8"]
    if mod.uses_time:
        imports.append("time")
    return "\n".join(["// Code generated by scripts/gen_api.py from docs/api; DO NOT EDIT.", "", "package wire", "", "import (", *[json.dumps(name) for name in sorted(imports)], ")", "", GO_BASE, *bodies])


def cpp_data(file: str, doc: dict) -> str:
    info = doc["info"]
    schemas = doc["components"]["schemas"]
    namespace = info.get("x-cpp-namespace", "handlers")
    lines = ["#pragma once", "", "#include <cstddef>", "#include <cstdint>",
             "#include <optional>", "#include <string>", "#include <unordered_map>",
             "#include <utility>", "#include <variant>", "#include <vector>"]
    lines += [f'#include "{header}"' for header in info.get("x-cpp-includes", [])]
    lines += ["", f"namespace {namespace} {{", ""]
    emitted, pending = set(), set()

    def type_name(schema: dict) -> str:
        if "$ref" in schema:
            name = schema["$ref"].removeprefix("#/components/schemas/")
            if name not in schemas:
                raise SchemaError(f"{file}: unknown data reference {name}")
            emit(name)
            return name
        if "x-cpp-type" in schema:
            value = schema["x-cpp-type"]
            if any(word in value for word in ("ptr", "time_point", "function", "Clock", "Worker")):
                raise SchemaError(f"{file}: runtime type {value} in data schema")
            return value
        if "oneOf" in schema:
            return "std::variant<" + ", ".join(type_name(alt) for alt in schema["oneOf"]) + ">"
        kind = schema.get("type")
        if kind == "array":
            return f"std::vector<{type_name(schema['items'])}>"
        if kind == "object" and "additionalProperties" in schema:
            return f"std::unordered_map<std::string, {type_name(schema['additionalProperties'])}>"
        native = {"integer": "std::int64_t", "number": "double", "boolean": "bool", "string": "std::string"}
        if kind in native:
            return native[kind]
        raise SchemaError(f"{file}: unsupported data field {schema}")

    def emit(name: str) -> None:
        if name in emitted:
            return
        if name in pending:
            raise SchemaError(f"{file}: {name} holds itself")
        pending.add(name)
        schema = schemas[name]
        if not schema.get("description"):
            raise SchemaError(f"{file}: {name} needs a description")
        if "enum" in schema:
            lines.extend([f"enum class {name} {{", *[f"    {cpp_enumerator(value)}," for value in schema["enum"]], "};", ""])
        elif schema.get("type") == "object" and "additionalProperties" not in schema:
            members = []
            for alias, value in schema.get("x-cpp-aliases", {}).items():
                members.append(f"    using {alias} = {type_name(value)};")
            required = schema.get("required", [])
            for prop, field_schema in schema.get("properties", {}).items():
                cpp_field_name(prop)
                inner = type_name(field_schema)
                if prop not in required:
                    inner = f"std::optional<{inner}>"
                initial = " { }"
                if "default" in field_schema:
                    default = field_schema["default"]
                    if isinstance(default, bool):
                        initial = " = " + ("true" if default else "false")
                    elif isinstance(default, (int, float)):
                        initial = f" = {default}"
                    elif field_schema.get("type") == "string":
                        initial = " = " + cpp_string(default)
                    else:
                        initial = f" = {inner}::{cpp_enumerator(default)}"
                members.append(f"    {inner} {prop}{initial};")
            lines.extend([f"struct {name} {{", *members,
                          f"    bool operator==(const {name}&) const = default;", "};", ""])
        else:
            inner = type_name(schema)
            lines.extend([f"using {name} = {inner};", ""])
        pending.remove(name)
        emitted.add(name)

    for name in schemas:
        emit(name)
    return "\n".join([*lines, "}", ""])


def outputs(cpp_out: Path | None, go_out: Path | None = None) -> dict[Path, str]:
    spec = Spec()
    spec.build()
    files: dict[Path, str] = {}
    if cpp_out is not None:
        schemas_h, schemas_cpp = cpp_schemas(spec)
        operations_h, operations_cpp = cpp_operations(spec)
        files[cpp_out / "schemas.hpp"] = schemas_h
        files[cpp_out / "schemas.cpp"] = schemas_cpp
        files[cpp_out / "operations.hpp"] = operations_h
        files[cpp_out / "operations.cpp"] = operations_cpp
        for file, doc in spec.data_docs.items():
            path = cpp_out / (Path(file).stem + ".hpp")
            if path in files:
                raise SchemaError(f"{file}: duplicate output {path.name}")
            files[path] = cpp_data(file, doc)
    if go_out is not None:
        files[go_out / "generated.go"] = go_file(spec)
    return files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cpp-out", type=Path, help="directory for the C++ sources (api/gen/)")
    parser.add_argument("--go-out", type=Path, help="directory for the Go wire package (internal/wire/)")
    args = parser.parse_args()
    if args.cpp_out is None and args.go_out is None:
        parser.error("give --cpp-out or --go-out")
    cpp_out = args.cpp_out.resolve() if args.cpp_out is not None else None
    go_out = args.go_out.resolve() if args.go_out is not None else None
    try:
        files = outputs(cpp_out, go_out)
    except SchemaError as error:
        print(f"gen_api: {error}", file=sys.stderr)
        return 2
    for path, text in files.items():
        current = path.read_text(encoding="utf-8") if path.exists() else None
        if current != text:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
    # The output directories are the generator's alone: what it no longer
    # writes goes.
    known = set(files)
    for d in (cpp_out,):
        if d is not None and d.exists():
            for p in d.iterdir():
                if p.is_file() and p not in known and p.suffix in (".py", ".hpp", ".cpp"):
                    p.unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
