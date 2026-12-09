#!/usr/bin/env python3
import argparse
import hashlib
import json
import re
import shutil
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple, Union


KEYWORDS = {
    "auto",
    "break",
    "case",
    "char",
    "const",
    "continue",
    "default",
    "do",
    "double",
    "else",
    "enum",
    "extern",
    "float",
    "for",
    "goto",
    "if",
    "inline",
    "int",
    "long",
    "register",
    "restrict",
    "return",
    "short",
    "signed",
    "sizeof",
    "static",
    "struct",
    "switch",
    "typedef",
    "union",
    "unsigned",
    "void",
    "volatile",
    "while",
    "_Bool",
    "_Complex",
    "_Imaginary",
}

CONTROL_KEYWORDS = {
    "break",
    "case",
    "continue",
    "default",
    "do",
    "else",
    "for",
    "goto",
    "if",
    "return",
    "switch",
    "while",
}

DECL_PREFIX_KEYWORDS = {
    "auto",
    "char",
    "const",
    "double",
    "enum",
    "extern",
    "float",
    "inline",
    "int",
    "long",
    "register",
    "restrict",
    "short",
    "signed",
    "static",
    "struct",
    "typedef",
    "union",
    "unsigned",
    "void",
    "volatile",
    "__extension__",
}

DECL_QUALIFIERS = {
    "const",
    "extern",
    "inline",
    "register",
    "restrict",
    "signed",
    "static",
    "unsigned",
    "volatile",
    "__extension__",
}

SYSTEM_TYPE_NAMES = {
    "FILE",
    "atomic_t",
    "bool",
    "char",
    "dev_t",
    "fmode_t",
    "gfp_t",
    "int",
    "kernel_cap_t",
    "loff_t",
    "long",
    "mode_t",
    "pid_t",
    "pte_t",
    "refcount_t",
    "s16",
    "s32",
    "s64",
    "s8",
    "sector_t",
    "short",
    "size_t",
    "spinlock_t",
    "ssize_t",
    "u16",
    "u32",
    "u64",
    "u8",
    "umode_t",
    "unsigned",
    "__s16",
    "__s32",
    "__s64",
    "__s8",
    "__u16",
    "__u32",
    "__u64",
    "__u8",
}

ATTRIBUTE_IDENTIFIERS = {
    "__always_inline",
    "__cold",
    "__exit",
    "__force",
    "__init",
    "__iomem",
    "__maybe_unused",
    "noinline",
    "__packed",
    "__printf",
    "__rcu",
    "__read_mostly",
    "__user",
    "__visible",
}

MULTI_CHAR_PUNCT = sorted(
    (
        "...",
        ">>=",
        "<<=",
        "->",
        "++",
        "--",
        "<=",
        ">=",
        "==",
        "!=",
        "&&",
        "||",
        "<<",
        ">>",
        "+=",
        "-=",
        "*=",
        "/=",
        "%=",
        "&=",
        "|=",
        "^=",
        "##",
        "::",
    ),
    key=len,
    reverse=True,
)

LOCAL_INCLUDE_RE = re.compile(r'^\s*#include\s+"([^"]+)"\s*$', re.M)
SYSTEM_INCLUDE_RE = re.compile(r'^\s*#include\s+(<[^>]+>)\s*$', re.M)
GUARD_IFNDEF_RE = re.compile(r"^\s*#ifndef\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
GUARD_DEFINE_RE = re.compile(r"^\s*#define\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
GUARD_ENDIF_RE = re.compile(r"^\s*#endif(?:\s*(?://.*|/\*.*\*/))?\s*$")
PP_DIRECTIVE_RE = re.compile(r"^\s*#\s*([A-Za-z_][A-Za-z0-9_]*)\b(.*)$")
DEFINE_NAME_RE = re.compile(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\b(.*)$")
IDENT_ONLY_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*$")
SIMPLE_NUMERIC_RE = re.compile(r"^\s*[0-9]+\s*$")
# Set from outside the sources (the DKMS Makefile), so never renamed.
EXTERNAL_MACRO_NAMES = {
    "FT_DVAGENT_HASH_OVERRIDE",
    "FT_DVAGENT_PATH_OVERRIDE",
    "FT_REQUIRE_FULL_COMPAT",
    "FT_REQUIRE_PIPE_GUARD",
    "FT_GENL_HAS_MCAST_FLAGS",
    "FT_GENL_HAS_MCAST_CAP_SYS_ADMIN",
    "FT_GENL_AUDITED_RECEIVER_LIFETIME",
    "FT_GENL_HAS_FILTERED_MULTICAST",
    "FT_IOCTL_AUDITED_SHARED_DISPATCH",
    "FT_IOCTL_AUDITED_X32",
    "FT_LSM_IOCTL_COMPAT_HEAD_PRESENT",
    "FT_LSM_IOCTL_COMPAT_UNION_PRESENT",
    "FT_LSM_HAS_FILE_IOCTL",
    "FT_LSM_HAS_FILE_IOCTL_COMPAT",
    "FT_LSM_HAS_DIRECTORY_TOPOLOGY",
    "FT_LSM_HAS_MOVE_MOUNT",
    "FT_HAS_UAPI_MOUNT",
    "FT_LSM_HAS_NFS_MOUNT_OPTS",
    "FT_NFS_MOUNT_API",
    "FT_NFS_FTRACE_REGS",
    "FT_NFS_FTRACE_PTREGS",
    "FT_LSM_HAS_HLIST",
    "FT_LSM_FILE_OPEN_HAS_CRED",
    "FT_TASK_KILL_USES_KERNEL_SIGINFO",
    "FT_TASK_WORK_HAS_NOTIFY_MODE",
    "FT_VMA_HAS_ITERATOR",
    "FT_D_REAL_TAKES_INODE",
    "FT_D_REAL_TAKES_TYPE",
    "FT_NSPROXY_COUNT_IS_REFCOUNT",
    "FT_LSM_XATTR_HAS_IDMAP",
    "FT_LSM_XATTR_HAS_USERNS",
    "FT_LSM_SETATTR_HAS_IDMAP",
    "FT_HAS_ACL_HOOKS",
    "FT_LSM_KEY_PERM_USES_ENUM",
    "FT_LSM_HAS_SCTP_BIND_CONNECT",
    "FT_LSM_HAS_BPF_HOOKS",
    "FT_LSM_HAS_PERF_EVENT_HOOKS",
    "FT_LSM_HAS_FS_CONTEXT_PARSE_PARAM",
    "FT_LSM_HAS_URING_HOOKS",
    "FT_LSM_HAS_URING_CMD",
    "FT_MKFS_EXT4_HASH_OVERRIDE",
    "FT_MKFS_EXT4_PATH_OVERRIDE",
    "FT_BLKID_HASH_OVERRIDE",
    "FT_BLKID_PATH_OVERRIDE",
}

# These names can have local extern declarations for vendor-header gaps.
# They still link to kernel exports: never rename them as module-private code.
KERNEL_API_NAMES = {
    "dm_get_md",
    "dm_put",
    "deny_write_access",
    "allow_write_access",
    "fput",
}

API_ALIAS_ALLOWLIST = {
    "atomic_add",
    "atomic_set",
    "atomic_sub_return",
    "copy_from_user",
    "crypto_alloc_shash",
    "crypto_free_shash",
    "crypto_shash_descsize",
    "crypto_shash_final",
    "crypto_shash_init",
    "crypto_shash_update",
    "d_path",
    "filp_close",
    "filp_open",
    "hlist_add_tail_rcu",
    "hlist_del_rcu",
    "idr_alloc",
    "idr_find",
    "idr_remove",
    "kernel_read",
    "kfree",
    "kmalloc",
    "kzalloc",
    "list_add",
    "list_add_tail",
    "list_del",
    "list_for_each_entry",
    "list_for_each_entry_safe",
    "lookup_address",
    "memcmp",
    "memcpy",
    "misc_deregister",
    "misc_register",
    "mutex_lock",
    "mutex_unlock",
    "register_kprobe",
    "spin_lock",
    "spin_lock_init",
    "spin_unlock",
    "strcmp",
    "strlen",
    "strncmp",
    "unregister_kprobe",
}

CONST_ALIAS_ALLOWLIST = {
    "AF_INET",
    "AF_INET6",
    "AF_UNIX",
    "CAP_SYS_ADMIN",
    "FMODE_READ",
    "FMODE_WRITE",
    "GFP_KERNEL",
    "MISC_DYNAMIC_MINOR",
    "PATH_MAX",
    "PTR_ERR",
    "SHA256_DIGEST_SIZE",
    "_PAGE_RW",
}

# Kernel container/iteration macros that take a struct-member *name* as a bare
# argument. That argument is indistinguishable from an ordinary identifier, so
# unless it is listed here the member declaration gets renamed while this use of
# it does not, and the flattened module fails to compile. Each entry is
# (owner_arg_idx, member_arg_idx): the owner arg names the iterator whose
# pointed-to struct owns the member, and the member arg is rewritten to match
# that struct's renamed field. Positions follow the kernel macro signatures.
FIELD_MACRO_SIGNATURES = {
    # list_for_each_entry(pos, head, member)
    "list_for_each_entry": (0, 2),
    # list_for_each_entry_safe(pos, n, head, member)
    "list_for_each_entry_safe": (0, 3),
    # hash_for_each(name, bkt, obj, member)
    "hash_for_each": (2, 3),
    # hash_for_each_possible(name, obj, member, key)
    "hash_for_each_possible": (1, 2),
    # hash_for_each_safe(name, bkt, tmp, obj, member)
    "hash_for_each_safe": (3, 4),
}

# Same problem, but the owner is named by an explicit *type* argument rather than
# an iterator expression, e.g. container_of(ptr, type, member). Each entry is
# (type_arg_idx, member_arg_idx); the type arg is parsed directly (it is the
# struct that owns the member) instead of having its type inferred. Without this
# the bare member argument is renamed as whatever identifier happens to be in
# scope with that name - which, when a local shares the member's name (as in
# container_of(head, struct X, head)), is the local's rename, not the field's.
TYPE_OWNER_FIELD_MACRO_SIGNATURES = {
    # container_of(ptr, type, member)
    "container_of": (1, 2),
    # list_first_entry(ptr, type, member)
    "list_first_entry": (1, 2),
    # offsetof(type, member) in ABI layout assertions
    "offsetof": (0, 1),
}


@dataclass(frozen=True)
class TypeRef:
    base_kind: str = ""
    base_name: str = ""
    pointer_depth: int = 0




@dataclass
class Token:
    kind: str
    text: str
    code_index: int = -1


@dataclass
class DeclaredEntry:
    name: str
    type_ref: TypeRef
    token: Token


@dataclass
class ScopedTypeInfo:
    name: str
    type_ref: TypeRef
    start: int
    end: int


@dataclass
class PPBlock:
    text: str


@dataclass
class FunctionInfo:
    name: str
    body_start: int
    body_end: int
    scope_ranges: List[Tuple[int, int]] = field(default_factory=list)
    params: Set[str] = field(default_factory=set)
    locals: Set[str] = field(default_factory=set)
    return_type: TypeRef = field(default_factory=TypeRef)
    param_types: Dict[str, TypeRef] = field(default_factory=dict)
    local_types: Dict[str, TypeRef] = field(default_factory=dict)
    scoped_local_types: List[ScopedTypeInfo] = field(default_factory=list)
    # Params and locals a macro defined inside the body refers to. The macro
    # text is not tokenized, so a renamed local would no longer match it; these
    # keep their names within this function.
    pinned: Set[str] = field(default_factory=set)


@dataclass
class FileState:
    path: Path
    relpath: str
    items: List[Union[Token, PPBlock]]
    code_tokens: List[Token]
    protected_names: Set[str]
    functions: List[FunctionInfo] = field(default_factory=list)
    tags: Set[str] = field(default_factory=set)
    typedefs: Set[str] = field(default_factory=set)
    function_names: Set[str] = field(default_factory=set)
    global_vars: Set[str] = field(default_factory=set)
    global_types: Dict[str, TypeRef] = field(default_factory=dict)


def fail(message: str) -> None:
    print(f"ERROR: {message}", file=sys.stderr)
    raise SystemExit(1)


def find_matching(tokens: Sequence[Token], start: int, left: str, right: str) -> int:
    depth = 1
    for idx in range(start + 1, len(tokens)):
        text = tokens[idx].text
        if text == left:
            depth += 1
        elif text == right:
            depth -= 1
            if depth == 0:
                return idx
    raise ValueError(f"unmatched {left} at token index {start}")


def find_matching_reverse(tokens: Sequence[Token], start: int, left: str, right: str) -> int:
    depth = 1
    for idx in range(start - 1, -1, -1):
        text = tokens[idx].text
        if text == right:
            depth += 1
        elif text == left:
            depth -= 1
            if depth == 0:
                return idx
    raise ValueError(f"unmatched {right} at token index {start}")


def prev_significant(tokens: Sequence[Token], idx: int) -> Optional[Token]:
    while idx >= 0:
        return tokens[idx]
    return None


def translate_type_ref(type_ref: TypeRef, global_mapping: Dict[str, str]) -> TypeRef:
    if type_ref.base_kind not in {"struct", "union", "enum", "typedef"}:
        return type_ref
    mapped = global_mapping.get(type_ref.base_name)
    if mapped is None:
        return type_ref
    return TypeRef(type_ref.base_kind, mapped, type_ref.pointer_depth)


def make_owner_key(kind: str, name: str) -> str:
    return f"{kind} {name}"


def owner_from_type(type_ref: TypeRef, operator: str) -> Optional[str]:
    if type_ref.base_kind not in {"struct", "union"}:
        return None
    if operator == "->":
        if type_ref.pointer_depth <= 0:
            return None
    elif operator == ".":
        if type_ref.pointer_depth != 0:
            return None
    else:
        return None
    return make_owner_key(type_ref.base_kind, type_ref.base_name)


STRING_OR_CHAR_RE = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')


def pp_directive_name(line: str) -> Optional[str]:
    match = PP_DIRECTIVE_RE.match(line)
    return match.group(1) if match else None


def net_brace_count(lines: Sequence[str]) -> int:
    count = 0
    for line in lines:
        code = STRING_OR_CHAR_RE.sub("", line.split("//", 1)[0])
        count += code.count("{") - code.count("}")
    return count


def hoist_conditional_open_braces(text: str) -> str:
    """Move a block-opening brace that every #if/#else branch repeats out of the
    conditional, e.g.

        #if NEW_API                       #if NEW_API
            for_each_vma(vmi, vma) {          for_each_vma(vmi, vma)
        #else                      ==>    #else
            for (...; ...; ...) {             for (...; ...; ...)
        #endif                            #endif
                                              {

    The analysis below matches braces over the tokens of every branch at once,
    so two opening braces closed by one would unbalance the whole file. Exactly
    one branch is compiled, so hoisting the brace keeps the code equivalent.

    Only branches inside a function body (their last line is indented) are
    rewritten. Alternative function signatures at file scope, each opening its
    body, are left to find_conditional_alt_function."""
    lines = text.splitlines(keepends=True)
    out: List[str] = []
    idx = 0
    while idx < len(lines):
        if pp_directive_name(lines[idx]) not in {"if", "ifdef", "ifndef"}:
            out.append(lines[idx])
            idx += 1
            continue

        # Split the conditional into its branches; give up on nesting.
        directives = [idx]
        depth = 1
        nested = False
        end = idx + 1
        while end < len(lines):
            name = pp_directive_name(lines[end])
            if name in {"if", "ifdef", "ifndef"}:
                depth += 1
                nested = True
            elif name == "endif":
                depth -= 1
                if depth == 0:
                    directives.append(end)
                    break
            elif name in {"elif", "else"} and depth == 1:
                directives.append(end)
            end += 1
        else:
            out.append(lines[idx])
            idx += 1
            continue

        has_else = any(
            pp_directive_name(lines[d]) == "else" for d in directives[1:-1]
        )
        branches = [
            (directives[i] + 1, directives[i + 1]) for i in range(len(directives) - 1)
        ]
        last_lines: List[int] = []
        hoistable = has_else and not nested and len(branches) >= 2
        for start, stop in branches:
            if not hoistable:
                break
            body = lines[start:stop]
            code_lines = [i for i in range(start, stop) if lines[i].strip()]
            if not code_lines:
                hoistable = False
                break
            last = code_lines[-1]
            stripped = lines[last].rstrip()
            if (
                net_brace_count(body) != 1
                or not stripped.endswith("{")
                or not lines[last][:1].isspace()
            ):
                hoistable = False
                break
            last_lines.append(last)

        if not hoistable:
            out.append(lines[idx])
            idx += 1
            continue

        indent = re.match(r"\s*", lines[last_lines[0]]).group(0)
        for line_idx in range(idx, end + 1):
            line = lines[line_idx]
            if line_idx in last_lines:
                line = line.rstrip()[:-1].rstrip()
                if not line.strip():
                    continue
                line += "\n"
            out.append(line)
        out.append(f"{indent}{{\n")
        idx = end + 1
    return "".join(out)


def tokenize_source(path: Path, relpath: Optional[str] = None) -> FileState:
    text = hoist_conditional_open_braces(path.read_text(encoding="utf-8"))
    items: List[Union[Token, PPBlock]] = []
    code_tokens: List[Token] = []
    protected_names: Set[str] = set(EXTERNAL_MACRO_NAMES) | KERNEL_API_NAMES | ATTRIBUTE_IDENTIFIERS
    i = 0
    line_start = True

    def push_token(kind: str, token_text: str) -> None:
        token = Token(kind=kind, text=token_text, code_index=len(code_tokens))
        items.append(token)
        code_tokens.append(token)

    while i < len(text):
        if line_start:
            j = i
            while j < len(text) and text[j] in " \t":
                j += 1
            if j < len(text) and text[j] == "#":
                start = i
                end = j
                while True:
                    newline = text.find("\n", end)
                    if newline == -1:
                        end = len(text)
                        break
                    end = newline + 1
                    line = text[start:end]
                    if line.rstrip().endswith("\\"):
                        continue
                    break
                raw = text[start:end]
                items.append(PPBlock(raw))
                i = end
                line_start = True
                continue

        ch = text[i]
        if ch in " \t\r\f\v":
            i += 1
            continue
        if ch == "\n":
            i += 1
            line_start = True
            continue
        line_start = False

        if text.startswith("//", i):
            newline = text.find("\n", i)
            if newline == -1:
                break
            i = newline
            line_start = True
            continue

        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                fail(f"unterminated block comment in {path}")
            comment = text[i : end + 2]
            i = end + 2
            line_start = comment.endswith("\n")
            continue

        if ch == '"' or ch == "'":
            quote = ch
            start = i
            i += 1
            while i < len(text):
                curr = text[i]
                if curr == "\\":
                    i += 2
                    continue
                if curr == quote:
                    i += 1
                    break
                i += 1
            else:
                fail(f"unterminated literal in {path}")
            push_token("string" if quote == '"' else "char", text[start:i])
            continue

        if ch == "." and text[i : i + 3] == "...":
            push_token("punct", "...")
            i += 3
            continue

        if ch.isalpha() or ch == "_":
            start = i
            i += 1
            while i < len(text) and (text[i].isalnum() or text[i] == "_"):
                i += 1
            push_token("ident", text[start:i])
            continue

        if ch.isdigit():
            start = i
            i += 1
            while i < len(text) and re.match(r"[A-Za-z0-9_.]", text[i]):
                i += 1
            push_token("number", text[start:i])
            continue

        matched = None
        for punct in MULTI_CHAR_PUNCT:
            if text.startswith(punct, i):
                matched = punct
                break
        if matched is not None:
            push_token("punct", matched)
            i += len(matched)
            continue

        push_token("punct", ch)
        i += 1

    return FileState(
        path=path,
        relpath=relpath if relpath is not None else path.name,
        items=items,
        code_tokens=code_tokens,
        protected_names=protected_names,
    )


def collect_defined_tags(tokens: Sequence[Token]) -> Set[str]:
    found: Set[str] = set()
    for idx, token in enumerate(tokens[:-2]):
        if token.text not in {"struct", "union", "enum"}:
            continue
        next_token = tokens[idx + 1]
        if next_token.kind != "ident":
            continue
        j = idx + 2
        while j < len(tokens) and tokens[j].text in ATTRIBUTE_IDENTIFIERS:
            j += 1
        if j < len(tokens) and tokens[j].text == "{":
            found.add(next_token.text)
    return found


def split_top_level(tokens: Sequence[Token], delimiter: str) -> List[List[Token]]:
    parts: List[List[Token]] = []
    current: List[Token] = []
    paren = bracket = brace = 0
    for token in tokens:
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
        elif text == "{":
            brace += 1
        elif text == "}":
            brace -= 1

        if (
            text == delimiter
            and paren == 0
            and bracket == 0
            and brace == 0
        ):
            parts.append(current)
            current = []
            continue
        current.append(token)
    parts.append(current)
    return parts


def trim_initializer(tokens: Sequence[Token]) -> List[Token]:
    paren = bracket = brace = 0
    for idx, token in enumerate(tokens):
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
        elif text == "{":
            brace += 1
        elif text == "}":
            brace -= 1
        elif text == "=" and paren == 0 and bracket == 0 and brace == 0:
            return list(tokens[:idx])
    return list(tokens)


def strip_trailing_suffixes(tokens: List[Token]) -> List[Token]:
    current = list(tokens)
    while current:
        last = current[-1].text
        if last == "]":
            depth = 1
            idx = len(current) - 2
            while idx >= 0:
                if current[idx].text == "]":
                    depth += 1
                elif current[idx].text == "[":
                    depth -= 1
                    if depth == 0:
                        current = current[:idx]
                        break
                idx -= 1
            else:
                break
            continue
        if last == ")":
            depth = 1
            idx = len(current) - 2
            while idx >= 0:
                if current[idx].text == ")":
                    depth += 1
                elif current[idx].text == "(":
                    depth -= 1
                    if depth == 0:
                        if idx + 1 < len(current) and current[idx + 1].text == "*":
                            idx = -1
                            break
                        prev = current[idx - 1].text if idx - 1 >= 0 else ""
                        if prev and (prev == ")" or prev == "]" or re.match(r"[A-Za-z_]", prev)):
                            current = current[:idx]
                            break
                        idx = -1
                        break
                idx -= 1
            if idx == -1:
                break
            continue
        break
    return current


def is_type_like(name: str, known_types: Set[str]) -> bool:
    return (
        name in KEYWORDS
        or name in DECL_QUALIFIERS
        or name in SYSTEM_TYPE_NAMES
        or name in ATTRIBUTE_IDENTIFIERS
        or name in known_types
    )


def find_declarator_name(
    tokens: Sequence[Token],
    known_types: Set[str],
    allow_known_name: bool = False,
) -> Optional[str]:
    base = strip_trailing_suffixes(trim_initializer(tokens))
    index = find_declarator_name_index(base, known_types, allow_known_name=allow_known_name)
    if index is None:
        return None
    return base[index].text


def find_declarator_name_index(
    tokens: Sequence[Token],
    known_types: Set[str],
    allow_known_name: bool = False,
) -> Optional[int]:
    base = strip_trailing_suffixes(trim_initializer(tokens))
    for idx in range(2, len(base) - 1):
        if base[idx].kind != "ident":
            continue
        if base[idx - 1].text != "*" or base[idx - 2].text != "(":
            continue
        if base[idx + 1].text != ")":
            continue
        if is_type_like(base[idx].text, known_types) and not allow_known_name:
            continue
        return idx
    for idx in range(len(base) - 1, -1, -1):
        token = base[idx]
        if token.kind != "ident":
            continue
        if idx > 0 and base[idx - 1].text in {"struct", "union", "enum"}:
            continue
        if is_type_like(token.text, known_types) and not allow_known_name:
            continue
        return idx
    return None


def parse_type_prefix(tokens: Sequence[Token], known_types: Set[str]) -> TypeRef:
    base_kind = ""
    base_name = ""
    idx = 0
    while idx < len(tokens):
        text = tokens[idx].text
        if text in DECL_QUALIFIERS or text in ATTRIBUTE_IDENTIFIERS or text == "*":
            idx += 1
            continue
        if text in {"struct", "union", "enum"} and idx + 1 < len(tokens) and tokens[idx + 1].kind == "ident":
            base_kind = text
            base_name = tokens[idx + 1].text
            idx += 2
            continue
        if tokens[idx].kind == "ident" and (text in known_types or text in SYSTEM_TYPE_NAMES):
            base_kind = "typedef" if text in known_types and text not in SYSTEM_TYPE_NAMES else "builtin"
            base_name = text
            idx += 1
            continue
        if text in KEYWORDS:
            if text not in CONTROL_KEYWORDS:
                base_kind = "builtin"
                base_name = text
            idx += 1
            continue
        break
    return TypeRef(base_kind, base_name, 0)


def count_pointer_depth(base: Sequence[Token], name_idx: int) -> int:
    depth = 0
    idx = name_idx - 1
    while idx >= 0:
        text = base[idx].text
        if text == "*":
            depth += 1
            idx -= 1
            continue
        if text in DECL_QUALIFIERS or text in ATTRIBUTE_IDENTIFIERS or text == "(":
            idx -= 1
            continue
        break
    return depth


def extract_declared_entries(
    tokens: Sequence[Token],
    known_types: Set[str],
) -> List[DeclaredEntry]:
    declaration = list(tokens)
    if declaration and declaration[-1].text == ";":
        declaration = declaration[:-1]
    if not declaration:
        return []

    allow_known_name = False
    if declaration[0].text == "typedef":
        declaration = declaration[1:]
        allow_known_name = True

    entries: List[DeclaredEntry] = []
    shared_base = TypeRef()
    for chunk in split_top_level(declaration, ","):
        base = strip_trailing_suffixes(trim_initializer(chunk))
        if not base:
            continue
        name_idx = find_declarator_name_index(base, known_types, allow_known_name=allow_known_name)
        if name_idx is None:
            continue
        type_ref = parse_type_prefix(base[:name_idx], known_types)
        if type_ref.base_name:
            shared_base = TypeRef(type_ref.base_kind, type_ref.base_name, 0)
        elif shared_base.base_name:
            type_ref = shared_base
        type_ref = TypeRef(type_ref.base_kind, type_ref.base_name, count_pointer_depth(base, name_idx))
        entries.append(DeclaredEntry(base[name_idx].text, type_ref, base[name_idx]))
    return entries


def extract_declared_type_map(
    tokens: Sequence[Token],
    known_types: Set[str],
) -> Dict[str, TypeRef]:
    return {entry.name: entry.type_ref for entry in extract_declared_entries(tokens, known_types)}


def find_direct_function_declarator(tokens: Sequence[Token]) -> Optional[Tuple[str, int, int]]:
    paren = bracket = 0
    for idx, token in enumerate(tokens):
        text = token.text
        if text == "(":
            if paren == 0 and bracket == 0:
                prev = tokens[idx - 1] if idx - 1 >= 0 else None
                if prev is not None and prev.kind == "ident" and prev.text not in KEYWORDS:
                    close = find_matching(tokens, idx, "(", ")")
                    return prev.text, idx, close
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
    return None


def infer_function_return_type(
    tokens: Sequence[Token],
    declarator: Tuple[str, int, int],
    known_types: Set[str],
) -> TypeRef:
    _, open_idx, _ = declarator
    name_idx = open_idx - 1
    if name_idx < 0:
        return TypeRef()
    base = list(tokens[:open_idx])
    type_ref = parse_type_prefix(base[:name_idx], known_types)
    return TypeRef(type_ref.base_kind, type_ref.base_name, count_pointer_depth(base, name_idx))


def looks_like_function_declaration(
    tokens: Sequence[Token],
    declarator: Tuple[str, int, int],
    known_types: Set[str],
) -> bool:
    _, open_idx, _ = declarator
    name_idx = open_idx - 1
    if name_idx < 0:
        return False
    prefix = list(tokens[:name_idx])
    if not prefix:
        return False
    paren = bracket = brace = 0
    for token in prefix:
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
        elif text == "{":
            brace += 1
        elif text == "}":
            brace -= 1
        elif text == "=" and paren == 0 and bracket == 0 and brace == 0:
            return False
    return starts_like_declaration(prefix, known_types)


def find_conditional_alt_function(
    tokens: Sequence[Token], brace_idx: int, func_name: str
) -> Optional[Tuple[int, int, int]]:
    segment_start = brace_idx + 1
    for idx in range(segment_start, len(tokens)):
        if tokens[idx].text == "}":
            return None
        if tokens[idx].text != "{":
            continue
        header = tokens[segment_start:idx]
        declarator = find_direct_function_declarator(header)
        if declarator is None:
            return None
        alt_name, _, _ = declarator
        if alt_name != func_name:
            return None
        return segment_start, idx, find_matching(tokens, idx, "{", "}")
    return None


def starts_like_declaration(tokens: Sequence[Token], known_types: Set[str]) -> bool:
    if not tokens:
        return False

    first = tokens[0].text
    if first in CONTROL_KEYWORDS:
        return False

    idx = 0
    saw_type = False
    while idx < len(tokens):
        text = tokens[idx].text
        if text in DECL_QUALIFIERS or text in ATTRIBUTE_IDENTIFIERS:
            idx += 1
            continue
        if text in DECL_PREFIX_KEYWORDS or text in SYSTEM_TYPE_NAMES or text in known_types:
            saw_type = True
            idx += 1
            continue
        if text in {"struct", "union", "enum"}:
            saw_type = True
            idx += 1
            if idx < len(tokens) and tokens[idx].kind == "ident":
                idx += 1
            continue
        if saw_type:
            return text in {"*", "(", "["} or tokens[idx].kind == "ident"
        return False
    return saw_type


def extract_declared_names(tokens: Sequence[Token], known_types: Set[str]) -> Set[str]:
    return {entry.name for entry in extract_declared_entries(tokens, known_types)}


def collect_params(tokens: Sequence[Token], known_types: Set[str]) -> Set[str]:
    return {entry.name for entry in extract_declared_entries(tokens, known_types)}


def collect_local_names(tokens: Sequence[Token], known_types: Set[str]) -> Set[str]:
    return set(collect_local_type_map(tokens, known_types))


def has_top_level_assign(statement: Sequence[Token]) -> bool:
    """True when the statement so far holds an "=" outside parentheses and
    brackets: a brace that follows opens an initializer ("struct x v = { 0 };",
    "p = (struct x){ ... };"), not a block, and must not end the statement."""
    paren = bracket = 0
    for token in statement:
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
        elif text == "=" and paren == 0 and bracket == 0:
            return True
    return False


def collect_local_type_map(tokens: Sequence[Token], known_types: Set[str]) -> Dict[str, TypeRef]:
    types: Dict[str, TypeRef] = {}
    statement: List[Token] = []
    paren = bracket = initializer = 0
    for token in tokens:
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1

        if text in {"{", "}"} and paren == 0 and bracket == 0:
            if text == "{" and (initializer > 0 or has_top_level_assign(statement)):
                initializer += 1
                statement.append(token)
                continue
            if text == "}" and initializer > 0:
                initializer -= 1
                statement.append(token)
                continue
            statement = []
            continue

        statement.append(token)
        if text == ";" and paren == 0 and bracket == 0:
            body = statement[:-1]
            if starts_like_declaration(body, known_types):
                types.update(extract_declared_type_map(statement, known_types))
            statement = []
    return types


def collect_scoped_local_types(
    tokens: Sequence[Token],
    start_idx: int,
    end_idx: int,
    known_types: Set[str],
) -> List[ScopedTypeInfo]:
    scoped: List[ScopedTypeInfo] = []
    statement: List[Token] = []
    paren = bracket = 0
    scope_stack: List[int] = [end_idx]
    idx = start_idx

    while idx < end_idx:
        token = tokens[idx]
        text = token.text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1

        if text == "{" and paren == 0 and bracket == 0:
            close_idx = find_matching(tokens, idx, "{", "}")
            if has_top_level_assign(statement):
                # An initializer: part of the declaration, not a new scope.
                statement.extend(tokens[idx : close_idx + 1])
                idx = close_idx + 1
                continue
            scope_stack.append(close_idx)
            statement = []
            idx += 1
            continue
        if text == "}" and paren == 0 and bracket == 0:
            if scope_stack and scope_stack[-1] == idx:
                scope_stack.pop()
            statement = []
            idx += 1
            continue

        statement.append(token)
        if text == ";" and paren == 0 and bracket == 0:
            body = statement[:-1]
            if starts_like_declaration(body, known_types):
                scope_end = scope_stack[-1] if scope_stack else end_idx
                for entry in extract_declared_entries(statement, known_types):
                    scoped.append(
                        ScopedTypeInfo(
                            name=entry.name,
                            type_ref=entry.type_ref,
                            start=entry.token.code_index,
                            end=scope_end,
                        )
                    )
            statement = []
        idx += 1
    return scoped


DEFINE_DIRECTIVE_RE = re.compile(r"^\s*#\s*define\b")
IDENTIFIER_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
TOKEN_PASTE_PREFIX_RE = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)\s*##")
TOKEN_PASTE_SUFFIX_RE = re.compile(r"##\s*([A-Za-z_][A-Za-z0-9_]*)")


def pin_macro_referenced_names(state: FileState) -> None:
    """Pin the params and locals that a #define inside a function body names,
    e.g. the "i" and "heads" of

        int prepare(struct security_hook_heads *heads)
        {
            int i = 0;
        #define PREPARE_HOOK(name) do { hooks[i].head = &heads->name; i++; } while (0);
            HOOK_LIST(PREPARE_HOOK)

    The macro body is kept as text, so renaming them in the code alone would
    leave the expansion referring to names that no longer exist."""
    last_code_index = -1
    for item in state.items:
        if isinstance(item, Token):
            last_code_index = item.code_index
            continue
        if not DEFINE_DIRECTIVE_RE.match(item.text):
            continue
        for function in state.functions:
            if function.body_start <= last_code_index < function.body_end:
                names = set(IDENTIFIER_RE.findall(item.text))
                function.pinned.update(names & (function.params | function.locals))
                break


def collect_token_paste_affixes(states: Sequence[FileState]) -> Tuple[Set[str], Set[str]]:
    """Fixed halves of identifiers that macros build by token pasting, e.g. the
    "hook_" of "hook_##name". The pasted name only exists after expansion, so a
    renamed "hook_file_open" would no longer be what "hook_##name" produces."""
    prefixes: Set[str] = set()
    suffixes: Set[str] = set()
    for state in states:
        for item in state.items:
            if not isinstance(item, PPBlock) or not DEFINE_DIRECTIVE_RE.match(item.text):
                continue
            prefixes.update(TOKEN_PASTE_PREFIX_RE.findall(item.text))
            suffixes.update(TOKEN_PASTE_SUFFIX_RE.findall(item.text))
    return prefixes, suffixes


def analyze_file(state: FileState, known_types: Set[str]) -> None:
    state.functions = []
    state.tags = set()
    state.typedefs = set()
    state.function_names = set()
    state.global_vars = set()
    state.global_types = {}

    tokens = state.code_tokens
    seg_start = 0
    brace_depth = 0
    idx = 0

    while idx < len(tokens):
        text = tokens[idx].text
        if text == "{":
            if brace_depth == 0:
                prev = tokens[idx - 1] if idx > 0 else None
                if prev is not None and prev.text == ")":
                    header = tokens[seg_start:idx]
                    declarator = find_direct_function_declarator(header)
                    if declarator is not None and looks_like_function_declaration(
                        header, declarator, known_types
                    ):
                        func_name, open_idx, close_idx = declarator
                        body_start = idx
                        scope_ranges: List[Tuple[int, int]] = []
                        params = collect_params(header[open_idx + 1 : close_idx], known_types)
                        param_types = extract_declared_type_map(
                            header[open_idx + 1 : close_idx],
                            known_types,
                        )
                        if open_idx + 1 <= close_idx - 1:
                            scope_ranges.append((seg_start + open_idx + 1, seg_start + close_idx - 1))
                        alt = find_conditional_alt_function(tokens, idx, func_name)
                        if alt is not None:
                            alt_start, body_start, body_end = alt
                            alt_header = tokens[alt_start:body_start]
                            alt_decl = find_direct_function_declarator(alt_header)
                            if alt_decl is not None:
                                _, alt_open_idx, alt_close_idx = alt_decl
                                params.update(
                                    collect_params(
                                        alt_header[alt_open_idx + 1 : alt_close_idx], known_types
                                    )
                                )
                                param_types.update(
                                    extract_declared_type_map(
                                        alt_header[alt_open_idx + 1 : alt_close_idx],
                                        known_types,
                                    )
                                )
                                if alt_open_idx + 1 <= alt_close_idx - 1:
                                    scope_ranges.append(
                                        (
                                            alt_start + alt_open_idx + 1,
                                            alt_start + alt_close_idx - 1,
                                        )
                                    )
                        else:
                            body_end = find_matching(tokens, idx, "{", "}")
                        if body_start + 1 <= body_end - 1:
                            scope_ranges.append((body_start + 1, body_end - 1))
                        body_tokens = tokens[body_start + 1 : body_end]
                        scoped_local_types = collect_scoped_local_types(
                            tokens,
                            body_start + 1,
                            body_end,
                            known_types,
                        )
                        local_types = collect_local_type_map(body_tokens, known_types)
                        locals_found = set(local_types)
                        state.functions.append(
                            FunctionInfo(
                                name=func_name,
                                body_start=body_start,
                                body_end=body_end,
                                scope_ranges=scope_ranges,
                                params=params,
                                locals=locals_found,
                                return_type=infer_function_return_type(header, declarator, known_types),
                                param_types=param_types,
                                local_types=local_types,
                                scoped_local_types=scoped_local_types,
                            )
                        )
                        state.function_names.add(func_name)
                        seg_start = body_end + 1
                        idx = body_end + 1
                        continue
            brace_depth += 1
        elif text == "}":
            brace_depth -= 1
        elif text == ";" and brace_depth == 0:
            segment = tokens[seg_start:idx]
            tags = collect_defined_tags(segment)
            state.tags.update(tags)

            if segment and segment[0].text == "typedef":
                state.typedefs.update(extract_declared_names(segment, known_types))
            else:
                declarator = find_direct_function_declarator(segment)
                if declarator is not None and looks_like_function_declaration(
                    segment, declarator, known_types
                ):
                    func_name, open_idx, close_idx = declarator
                    params = collect_params(segment[open_idx + 1 : close_idx], known_types)
                    param_types = extract_declared_type_map(
                        segment[open_idx + 1 : close_idx],
                        known_types,
                    )
                    scope_ranges: List[Tuple[int, int]] = []
                    if open_idx + 1 <= close_idx - 1:
                        scope_ranges.append((seg_start + open_idx + 1, seg_start + close_idx - 1))
                    state.functions.append(
                        FunctionInfo(
                            name=func_name,
                            body_start=seg_start + open_idx,
                            body_end=seg_start + close_idx,
                            scope_ranges=scope_ranges,
                            params=params,
                            locals=set(),
                            return_type=infer_function_return_type(segment, declarator, known_types),
                            param_types=param_types,
                        )
                    )
                    state.function_names.add(func_name)
                elif not (tags and segment and segment[-1].text == "}") and starts_like_declaration(
                    segment, known_types
                ):
                    state.global_vars.update(extract_declared_names(segment, known_types))
                    state.global_types.update(extract_declared_type_map(segment, known_types))
            seg_start = idx + 1
        idx += 1

    pin_macro_referenced_names(state)


def collect_struct_field_map(
    state: FileState,
    known_types: Set[str],
) -> Tuple[Dict[str, Dict[str, TypeRef]], Dict[int, Tuple[str, str]]]:
    fields: Dict[str, Dict[str, TypeRef]] = {}
    positions: Dict[int, Tuple[str, str]] = {}
    tokens = state.code_tokens
    idx = 0
    while idx + 2 < len(tokens):
        token = tokens[idx]
        if token.text not in {"struct", "union"}:
            idx += 1
            continue
        name_token = tokens[idx + 1]
        if name_token.kind != "ident":
            idx += 1
            continue
        brace_idx = idx + 2
        while brace_idx < len(tokens) and tokens[brace_idx].text in ATTRIBUTE_IDENTIFIERS:
            brace_idx += 1
        if brace_idx >= len(tokens) or tokens[brace_idx].text != "{":
            idx += 1
            continue

        owner = make_owner_key(token.text, name_token.text)
        body_end = find_matching(tokens, brace_idx, "{", "}")
        for chunk in split_top_level(tokens[brace_idx + 1 : body_end], ";"):
            if not chunk or not starts_like_declaration(chunk, known_types):
                continue
            for entry in extract_declared_entries(chunk, known_types):
                fields.setdefault(owner, {})[entry.name] = entry.type_ref
                positions[entry.token.code_index] = (owner, entry.name)
        idx = body_end + 1
    return fields, positions


def build_function_return_map(states: Sequence[FileState]) -> Dict[str, TypeRef]:
    returns: Dict[str, TypeRef] = {}
    for state in states:
        for function in state.functions:
            if function.return_type.base_name:
                returns[function.name] = function.return_type
    return returns


def lookup_symbol_type(
    state: FileState,
    current_function: Optional[FunctionInfo],
    name: str,
    code_index: int,
) -> TypeRef:
    if current_function is not None:
        best_start = -1
        best_type = TypeRef()
        for scoped in current_function.scoped_local_types:
            if scoped.name != name:
                continue
            if scoped.start <= code_index <= scoped.end and scoped.start >= best_start:
                best_start = scoped.start
                best_type = scoped.type_ref
        if best_start >= 0:
            return best_type
        if name in current_function.local_types:
            return current_function.local_types[name]
        if name in current_function.param_types:
            return current_function.param_types[name]
    return state.global_types.get(name, TypeRef())


def find_function_for_code_index(
    functions: Sequence[FunctionInfo],
    code_index: int,
) -> Optional[FunctionInfo]:
    for function in functions:
        if function.body_start <= code_index <= function.body_end:
            return function
    return None


def owner_from_iterator_type(type_ref: TypeRef) -> Optional[str]:
    if type_ref.base_kind not in {"struct", "union"}:
        return None
    return make_owner_key(type_ref.base_kind, type_ref.base_name)


def collect_states(src_dir: Path) -> List[FileState]:
    states: List[FileState] = []
    for path in sorted(src_dir.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix not in {".c", ".h"}:
            continue
        states.append(tokenize_source(path, path.relative_to(src_dir).as_posix()))
    if not states:
        fail(f"no .c/.h files found under {src_dir}")
    return states


def list_files(src_dir: Path, suffix: str) -> List[str]:
    return sorted(
        path.relative_to(src_dir).as_posix()
        for path in src_dir.rglob(f"*{suffix}")
        if path.is_file()
    )


def find_local_includes(text: str) -> List[str]:
    return [match.group(1) for match in LOCAL_INCLUDE_RE.finditer(text)]


def build_header_lookup(headers: Sequence[str]) -> Tuple[Dict[str, str], Set[str]]:
    exact = {name: name for name in headers}
    by_base: Dict[str, str] = {}
    ambiguous: Set[str] = set()
    for name in headers:
        base = Path(name).name
        if base in by_base and by_base[base] != name:
            ambiguous.add(base)
        else:
            by_base[base] = name
    for base in ambiguous:
        by_base.pop(base, None)
    return {**by_base, **exact}, ambiguous


def resolve_bundle_sources(src_dir: Path, requested: Sequence[str]) -> List[str]:
    discovered = list_files(src_dir, ".c")
    if not requested:
        return discovered

    missing = [name for name in requested if name not in discovered]
    extras = [name for name in discovered if name not in set(requested)]
    if missing:
        fail(f"missing bundle source files: {', '.join(missing)}")
    if extras:
        fail(f"unexpected .c files not listed for bundling: {', '.join(extras)}")
    return list(requested)


def build_header_dependency_graph(src_dir: Path, headers: Sequence[str]) -> Dict[str, List[str]]:
    lookup, ambiguous = build_header_lookup(headers)
    graph: Dict[str, List[str]] = {}
    for name in headers:
        path = src_dir / name
        if not path.is_file():
            fail(f"missing header file for flattening: {path}")
        includes = find_local_includes(path.read_text(encoding="utf-8"))
        resolved: List[str] = []
        missing: List[str] = []
        for include in includes:
            target = lookup.get(include)
            if target is not None:
                resolved.append(target)
            elif include in ambiguous:
                fail(f"header {name} references ambiguous local header basename: {include}")
            else:
                missing.append(include)
        if missing:
            fail(f"header {name} references local headers not listed for flattening: {', '.join(missing)}")
        graph[name] = resolved
    return graph


def topo_sort_headers(headers: Sequence[str], graph: Dict[str, List[str]]) -> List[str]:
    visiting: Set[str] = set()
    visited: Set[str] = set()
    order: List[str] = []

    def walk(name: str, stack: List[str]) -> None:
        if name in visiting:
            cycle = " -> ".join(stack + [name])
            fail(f"header include cycle detected: {cycle}")
        if name in visited:
            return
        visiting.add(name)
        for dep in graph.get(name, []):
            walk(dep, stack + [name])
        visiting.remove(name)
        visited.add(name)
        order.append(name)

    for name in headers:
        walk(name, [])
    return order


def resolve_flatten_headers(src_dir: Path, requested: Sequence[str]) -> List[str]:
    discovered = list_files(src_dir, ".h")
    if not discovered:
        return []

    if requested:
        missing = [name for name in requested if name not in discovered]
        extras = [name for name in discovered if name not in set(requested)]
        if missing:
            fail(f"missing header files for flattening: {', '.join(missing)}")
        if extras:
            fail(f"unexpected .h files not listed for flattening: {', '.join(extras)}")
        graph = build_header_dependency_graph(src_dir, requested)
        order = list(requested)
        positions = {name: idx for idx, name in enumerate(order)}
        for name, deps in graph.items():
            for dep in deps:
                if positions[dep] >= positions[name]:
                    fail(
                        f"header flatten order is invalid: {dep} must appear before {name}"
                    )
        topo_sort_headers(order, graph)
        return order

    graph = build_header_dependency_graph(src_dir, discovered)
    return topo_sort_headers(discovered, graph)


def strip_local_include_lines(text: str) -> str:
    lines: List[str] = []
    for line in text.splitlines(keepends=True):
        if LOCAL_INCLUDE_RE.match(line):
            continue
        lines.append(line)
    stripped = "".join(lines).lstrip("\n")
    if stripped and not stripped.endswith("\n"):
        stripped += "\n"
    return stripped


def strip_header_guard(text: str, header_name: str) -> str:
    lines = text.splitlines(keepends=True)
    non_empty = [idx for idx, line in enumerate(lines) if line.strip()]
    if len(non_empty) < 3:
        fail(f"header {header_name} is too short to contain a recognizable include guard")

    first_idx = non_empty[0]
    second_idx = non_empty[1]
    last_idx = non_empty[-1]

    ifndef_match = GUARD_IFNDEF_RE.match(lines[first_idx])
    define_match = GUARD_DEFINE_RE.match(lines[second_idx])
    endif_match = GUARD_ENDIF_RE.match(lines[last_idx])

    if ifndef_match is None or define_match is None or endif_match is None:
        fail(f"header {header_name} does not use a recognizable include guard shape")
    if ifndef_match.group(1) != define_match.group(1):
        fail(f"header {header_name} include guard identifiers do not match")

    core = "".join(lines[second_idx + 1 : last_idx]).strip("\n")
    if not core:
        return ""
    return core + "\n"


def ensure_no_local_includes(text: str, context: str) -> None:
    match = LOCAL_INCLUDE_RE.search(text)
    if match is not None:
        fail(f"{context} still contains a local include: {match.group(0)}")


def render_flattened_header(src_dir: Path, header_name: str) -> str:
    text = (src_dir / header_name).read_text(encoding="utf-8")
    text = strip_header_guard(text, header_name)
    text = strip_local_include_lines(text)
    ensure_no_local_includes(text, f"flattened header {header_name}")
    return text


def render_flattened_source(src_dir: Path, source_name: str) -> str:
    text = (src_dir / source_name).read_text(encoding="utf-8")
    text = strip_local_include_lines(text)
    ensure_no_local_includes(text, f"flattened source {source_name}")
    return text


def flatten_to_single_c(
    src_dir: Path,
    headers: Sequence[str],
    bundle_sources: Sequence[str],
    output_file: str,
) -> None:
    if not headers or not bundle_sources:
        return

    output_path = src_dir / output_file
    output_resolved = output_path.resolve()
    bundle_resolved = {(src_dir / source_name).resolve() for source_name in bundle_sources}
    if output_path.exists() and output_resolved not in bundle_resolved:
        output_path.unlink()

    parts: List[str] = []
    for header_name in headers:
        rendered = render_flattened_header(src_dir, header_name)
        if rendered:
            parts.append(rendered)
    for source_name in bundle_sources:
        rendered = render_flattened_source(src_dir, source_name)
        if rendered:
            parts.append(rendered)

    rendered_output = "".join(parts)
    ensure_no_local_includes(rendered_output, output_file)
    if rendered_output and not rendered_output.endswith("\n"):
        rendered_output += "\n"
    output_path.write_text(rendered_output, encoding="utf-8")

    for header_name in headers:
        (src_dir / header_name).unlink()
    for source_name in bundle_sources:
        source_path = src_dir / source_name
        if source_path.resolve() != output_resolved:
            source_path.unlink()
    for directory in sorted((p for p in src_dir.rglob("*") if p.is_dir()), reverse=True):
        try:
            directory.rmdir()
        except OSError:
            pass


def parse_pp_directive(line: str) -> Tuple[Optional[str], str]:
    match = PP_DIRECTIVE_RE.match(line)
    if match is None:
        return None, ""
    return match.group(1), match.group(2).strip()


def split_text_units(text: str) -> List[Tuple[str, str]]:
    lines = text.splitlines(keepends=True)
    units: List[Tuple[str, str]] = []
    i = 0
    while i < len(lines):
        if lines[i].lstrip().startswith("#"):
            start = i
            i += 1
            while i < len(lines) and lines[i - 1].rstrip("\n").endswith("\\"):
                i += 1
            units.append(("pp", "".join(lines[start:i])))
            continue

        start = i
        i += 1
        while i < len(lines) and not lines[i].lstrip().startswith("#"):
            i += 1
        units.append(("code", "".join(lines[start:i])))
    return units


def collect_macro_names(text: str) -> List[str]:
    seen: Set[str] = set()
    ordered: List[str] = []
    for line in text.splitlines():
        match = DEFINE_NAME_RE.match(line)
        if match is None:
            continue
        name = match.group(1)
        if name in EXTERNAL_MACRO_NAMES or name in KEYWORDS:
            continue
        if name not in seen:
            seen.add(name)
            ordered.append(name)
    return ordered


def collect_simple_macro_values(lines: Sequence[str]) -> Dict[str, str]:
    values: Dict[str, str] = {}
    # C splices physical lines before removing comments; neither operation may
    # insert a space into an identifier or treat a quoted URL as a comment.
    text = re.sub(r"\\\r?\n", "", "".join(lines))
    text = re.sub(
        r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*',
        lambda match: " " if match.group(0).startswith(("/*", "//")) else match.group(0),
        text, flags=re.S,
    )
    for line in text.splitlines():
        match = DEFINE_NAME_RE.match(line)
        if match is None or match.group(2).startswith("("):
            continue
        name = match.group(1)
        body = match.group(2).strip()
        if not body:
            continue
        values[name] = body
    return values


def collect_boolean_macro_conditions(lines: Sequence[str]) -> Dict[str, str]:
    conditions: Dict[str, str] = {}
    for idx in range(len(lines) - 4):
        kind, rest = parse_pp_directive(lines[idx])
        if kind != "if":
            continue

        define_true = DEFINE_NAME_RE.match(lines[idx + 1])
        else_kind, _ = parse_pp_directive(lines[idx + 2])
        define_false = DEFINE_NAME_RE.match(lines[idx + 3])
        endif_kind, _ = parse_pp_directive(lines[idx + 4])

        if define_true is None or define_false is None:
            continue
        if else_kind != "else" or endif_kind != "endif":
            continue

        name_true = define_true.group(1)
        value_true = define_true.group(2).strip()
        name_false = define_false.group(1)
        value_false = define_false.group(2).strip()

        if name_true != name_false:
            continue

        if value_true == "1" and value_false == "0":
            conditions[name_true] = rest
        elif value_true == "0" and value_false == "1":
            conditions[name_true] = f"!({rest})"
    return conditions


def make_macro_mapping(
    macro_names: Sequence[str],
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
) -> Dict[str, str]:
    used: Set[str] = set(global_mapping.values())
    used.update(local_mapping.values())
    mapping: Dict[str, str] = {}
    for name in macro_names:
        if name in EXTERNAL_MACRO_NAMES or name in KEYWORDS:
            continue
        mapping[name] = stable_name("macro", "global", name, used)
    return mapping


def rewrite_identifiers_in_text(text: str, mapping: Dict[str, str]) -> str:
    if not mapping:
        return text

    out: List[str] = []
    i = 0
    while i < len(text):
        if text.startswith("//", i):
            newline = text.find("\n", i)
            if newline == -1:
                out.append(text[i:])
                break
            out.append(text[i:newline + 1])
            i = newline + 1
            continue

        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                fail("unterminated block comment while rewriting identifiers")
            out.append(text[i:end + 2])
            i = end + 2
            continue

        ch = text[i]
        if ch in {'"', "'"}:
            quote = ch
            start = i
            i += 1
            while i < len(text):
                curr = text[i]
                if curr == "\\":
                    i += 2
                    continue
                if curr == quote:
                    i += 1
                    break
                i += 1
            out.append(text[start:i])
            continue

        if ch.isalpha() or ch == "_":
            start = i
            i += 1
            while i < len(text) and (text[i].isalnum() or text[i] == "_"):
                i += 1
            name = text[start:i]
            out.append(mapping.get(name, name))
            continue

        out.append(ch)
        i += 1

    return "".join(out)


def normalize_system_include_line(line: str) -> Optional[str]:
    match = SYSTEM_INCLUDE_RE.match(line)
    if match is None:
        return None
    return f"#include {match.group(1)}\n"


def substitute_condition_expression(
    expr: str,
    simple_values: Dict[str, str],
    boolean_conditions: Dict[str, str],
) -> str:
    # Keep quoted preprocessing tokens and comments opaque in both recursive
    # expansion and external-probe guarding, including literal prefixes.
    # Comments are preprocessing whitespace around defined's operand too.
    trivia = r"(?:\s|/\*[\s\S]*?\*/)*"
    pattern = (
        rf"(?:u8|[uUL])?(?:{STRING_OR_CHAR_RE.pattern})|"
        r"/\*[\s\S]*?\*/|//[^\n]*|"
        rf"\bdefined{trivia}(?:\({trivia}[A-Za-z_]\w*{trivia}\)|[A-Za-z_]\w*)|\b[A-Za-z_]\w*\b"
    )
    expanding: Set[str] = set()

    def expand(match: re.Match) -> str:
        name = match.group(0)
        if name in EXTERNAL_MACRO_NAMES or name in expanding:
            return name
        value = boolean_conditions.get(name)
        if value is not None:
            value = f"({value})"
        else:
            value = simple_values.get(name)
        if value is None:
            return name
        expanding.add(name)
        value = re.sub(pattern, expand, value.strip())
        expanding.remove(name)
        return f" {value} "

    # Local aliases also occur inside composite gates. Never expand the
    # operand of defined(), function-like macros, or target-supplied probes.
    expr = re.sub(pattern, expand, expr)
    # Hoisted includes precede local probe defaults. Guard each external term
    # in composite gates too, without rewriting the operand of defined(...).
    return re.sub(
        pattern,
        lambda match: f"(defined({match.group(0)}) ? {match.group(0)} : 0)"
        if match.group(0) in EXTERNAL_MACRO_NAMES else match.group(0),
        expr.strip(),
    )


def rewrite_condition_line(
    line: str,
    simple_values: Dict[str, str],
    boolean_conditions: Dict[str, str],
) -> str:
    kind, rest = parse_pp_directive(line)
    if kind not in {"if", "elif"}:
        return line if line.endswith("\n") else line + "\n"
    return f"#{kind} {substitute_condition_expression(rest, simple_values, boolean_conditions)}\n"


def collect_conditional_block(lines: Sequence[str], start: int) -> Tuple[List[str], int]:
    depth = 0
    block: List[str] = []
    idx = start
    while idx < len(lines):
        line = lines[idx]
        kind, _ = parse_pp_directive(line)
        if kind in {"if", "ifdef", "ifndef"}:
            depth += 1
        elif kind == "endif":
            depth -= 1
        block.append(line)
        idx += 1
        if depth == 0:
            return block, idx
    fail("unterminated preprocessor conditional block in flattened trammel.c")


def is_include_only_block(lines: Sequence[str]) -> bool:
    include_found = False
    for line in lines:
        if not line.strip():
            continue
        kind, _ = parse_pp_directive(line)
        if kind is None:
            return False
        if kind not in {"if", "ifdef", "ifndef", "elif", "else", "endif", "include"}:
            return False
        if kind == "include":
            include_found = True
    return include_found


def split_conditional_system_includes(
    lines: Sequence[str],
    simple_values: Dict[str, str],
    boolean_conditions: Dict[str, str],
    unconditional_includes: Set[str],
) -> Tuple[List[str], List[str]]:
    """Lift system includes from a mixed conditional block.

    A flattened source can contain a platform-specific implementation with
    system headers immediately before it.  Keep those headers in an equivalent
    conditional block at the top of the generated file, while retaining the
    implementation (and its original condition) in the body.
    """
    include_block: List[str] = []
    body_block: List[str] = []
    include_written = False

    for line in lines:
        kind, _ = parse_pp_directive(line)
        if kind == "include":
            normalized = normalize_system_include_line(line)
            if normalized is not None:
                if normalized not in unconditional_includes:
                    include_block.append(normalized)
                    include_written = True
                continue

        if kind in {"if", "ifdef", "ifndef", "elif", "else", "endif"}:
            include_block.append(
                rewrite_condition_line(line, simple_values, boolean_conditions)
                if kind in {"if", "elif"}
                else (line if line.endswith("\n") else line + "\n")
            )
        body_block.append(line)

    return (include_block if include_written else []), body_block


def extract_top_includes(
    text: str,
    simple_values: Dict[str, str],
    boolean_conditions: Dict[str, str],
) -> Tuple[List[str], str]:
    lines = text.splitlines(keepends=True)
    top_includes: List[str] = []
    unconditional_includes: Set[str] = set()
    seen_blocks: Set[str] = set()
    body: List[str] = []
    idx = 0

    while idx < len(lines):
        line = lines[idx]
        kind, _ = parse_pp_directive(line)

        if kind == "include":
            normalized = normalize_system_include_line(line)
            if normalized is not None and normalized not in unconditional_includes:
                unconditional_includes.add(normalized)
                top_includes.append(normalized)
            idx += 1
            continue

        if kind in {"if", "ifdef", "ifndef"}:
            block, next_idx = collect_conditional_block(lines, idx)
            if is_include_only_block(block):
                rewritten: List[str] = []
                include_count = 0
                for block_line in block:
                    block_kind, _ = parse_pp_directive(block_line)
                    if block_kind == "include":
                        normalized = normalize_system_include_line(block_line)
                        if normalized is not None and normalized not in unconditional_includes:
                            rewritten.append(normalized)
                            include_count += 1
                        continue
                    if block_kind in {"if", "elif"}:
                        rewritten.append(
                            rewrite_condition_line(
                                block_line,
                                simple_values,
                                boolean_conditions,
                            )
                        )
                    else:
                        rewritten.append(block_line if block_line.endswith("\n") else block_line + "\n")

                block_text = "".join(rewritten)
                if include_count > 0 and block_text not in seen_blocks:
                    seen_blocks.add(block_text)
                    top_includes.append(block_text)
            else:
                include_block, body_block = split_conditional_system_includes(
                    block,
                    simple_values,
                    boolean_conditions,
                    unconditional_includes,
                )
                include_text = "".join(include_block)
                if include_text and include_text not in seen_blocks:
                    seen_blocks.add(include_text)
                    top_includes.append(include_text)
                body.extend(body_block)
            idx = next_idx
            continue

        body.append(line)
        idx += 1

    body_text = "".join(body).lstrip("\n")
    return top_includes, body_text


def update_brace_depths(
    text: str,
    brace_depth: int,
    paren_depth: int,
    bracket_depth: int,
) -> Tuple[int, int, int]:
    i = 0
    while i < len(text):
        ch = text[i]
        if ch in {'"', "'"}:
            quote = ch
            i += 1
            while i < len(text):
                curr = text[i]
                if curr == "\\":
                    i += 2
                    continue
                if curr == quote:
                    i += 1
                    break
                i += 1
            continue

        if text.startswith("//", i):
            break
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                break
            i = end + 2
            continue

        if ch == "{":
            brace_depth += 1
        elif ch == "}":
            brace_depth -= 1
        elif ch == "(":
            paren_depth += 1
        elif ch == ")":
            paren_depth -= 1
        elif ch == "[":
            bracket_depth += 1
        elif ch == "]":
            bracket_depth -= 1
        i += 1

    return brace_depth, paren_depth, bracket_depth


def is_label_line(text: str) -> bool:
    stripped = text.strip()
    return bool(
        re.match(r"^(case\b.*|default)\s*:\s*$", stripped)
        or re.match(r"^[A-Za-z_][A-Za-z0-9_]*\s*:\s*$", stripped)
    )


def starts_control_header(text: str) -> bool:
    stripped = text.strip()
    return bool(
        re.match(r"^(if|for|while|switch)\s*\(", stripped)
        or stripped.startswith("else")
        or stripped == "do"
        or stripped.startswith("do{")
    )


def is_packable_statement(text: str) -> bool:
    stripped = text.strip()
    if not stripped or not stripped.endswith(";"):
        return False
    if stripped.startswith("#"):
        return False
    if "{" in stripped or "}" in stripped:
        return False
    if is_label_line(stripped):
        return False
    if starts_control_header(stripped):
        return False
    return True


def compact_code_chunk(text: str) -> str:
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines:
        return ""

    out: List[str] = []
    packed_line = ""
    brace_depth = 0
    paren_depth = 0
    bracket_depth = 0
    max_line_len = 4096

    for line in lines:
        in_code_block = brace_depth > 0 and paren_depth == 0 and bracket_depth == 0
        if in_code_block and is_packable_statement(line):
            candidate = line if not packed_line else f"{packed_line} {line}"
            if packed_line and len(candidate) > max_line_len:
                out.append(packed_line)
                packed_line = line
            else:
                packed_line = candidate
        else:
            if packed_line:
                out.append(packed_line)
                packed_line = ""
            out.append(line)

        brace_depth, paren_depth, bracket_depth = update_brace_depths(
            line,
            brace_depth,
            paren_depth,
            bracket_depth,
        )
        if brace_depth == 0 and packed_line:
            out.append(packed_line)
            packed_line = ""

    if packed_line:
        out.append(packed_line)

    return "".join(item + "\n" for item in out)


def compact_final_output(text: str) -> str:
    parts: List[str] = []
    for kind, chunk in split_text_units(text):
        if kind == "pp":
            pp_text = chunk.rstrip("\n")
            if pp_text:
                parts.append(pp_text + "\n")
            continue
        parts.append(compact_code_chunk(chunk))
    rendered = "".join(parts).lstrip("\n")
    if rendered and not rendered.endswith("\n"):
        rendered += "\n"
    return rendered


def transform_flattened_output(
    text: str,
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
) -> Tuple[str, Dict[str, str], List[str]]:
    # Include extraction and boolean gates must see the same logical lines as
    # the macro collector, not a dangling backslash from a physical #define.
    text = re.sub(r"\\\r?\n", "", text)
    lines = text.splitlines(keepends=True)
    macro_names = collect_macro_names(text)
    simple_values = collect_simple_macro_values(lines)
    boolean_conditions = collect_boolean_macro_conditions(lines)
    top_includes, body_text = extract_top_includes(text, simple_values, boolean_conditions)
    ensure_no_local_includes(body_text, "flattened body")
    include_match = SYSTEM_INCLUDE_RE.search(body_text)
    if include_match is not None:
        fail(f"system include escaped top include block: {include_match.group(0)}")
    macro_mapping = make_macro_mapping(macro_names, global_mapping, local_mapping)
    pp_mapping = dict(global_mapping)
    pp_mapping.update(macro_mapping)

    include_text = "".join(top_includes)
    combined = include_text
    if include_text and body_text:
        combined += "\n"
    # Code globals were already resolved per file; applying them again would
    # also rename unrelated kernel members (e.g. kretprobe.kp vs setup.c's kp).
    # Preprocessor bodies still need both global and macro substitutions.
    combined += "".join(
        rewrite_identifiers_in_text(chunk, pp_mapping if kind == "pp" else macro_mapping)
        for kind, chunk in split_text_units(body_text)
    )
    combined = compact_final_output(combined)
    ensure_no_local_includes(combined, "final flattened output")
    return combined, macro_mapping, top_includes


def postprocess_flattened_output(
    output_path: Path,
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
    struct_fields: Dict[str, Dict[str, TypeRef]],
) -> Tuple[Dict[str, str], List[str], Dict[str, str], Dict[str, str], Dict[str, str]]:
    text = output_path.read_text(encoding="utf-8")
    combined, macro_mapping, top_includes = transform_flattened_output(
        text,
        global_mapping,
        local_mapping,
    )
    output_path.write_text(combined, encoding="utf-8")
    final_state = tokenize_source(output_path)
    pinned_fields = collect_macro_referenced_fields(final_state)
    field_mapping = make_field_mapping(
        struct_fields,
        global_mapping,
        local_mapping,
        macro_mapping,
        pinned_fields,
    )
    used: Set[str] = set(global_mapping.values())
    used.update(local_mapping.values())
    used.update(macro_mapping.values())
    used.update(field_mapping.values())
    api_targets, const_targets = collect_alias_targets(final_state)
    api_aliases = make_alias_mapping(api_targets, "api", used)
    const_aliases = make_alias_mapping(const_targets, "const", used)
    rewritten = rewrite_final_state(
        final_state,
        translate_field_mapping(field_mapping, global_mapping),
        api_aliases,
        const_aliases,
    )
    rewritten = normalize_error_directives(rewritten)
    rewritten = inject_alias_definitions(rewritten, api_aliases, const_aliases)
    rewritten = compact_final_output(rewritten)
    output_path.write_text(rewritten, encoding="utf-8")
    return macro_mapping, top_includes, field_mapping, api_aliases, const_aliases


BASIC_TYPE_WORDS = {
    "_Bool",
    "char",
    "const",
    "double",
    "float",
    "int",
    "long",
    "short",
    "signed",
    "unsigned",
    "void",
    "volatile",
}
TYPE_ALIAS_MACRO_RE = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z_][A-Za-z0-9_\s]*?)\s*$"
)


def collect_macro_type_aliases(states: Sequence[FileState]) -> Set[str]:
    """Object-like macros that expand to a plain type, e.g.
    "#define SCAN_ACTOR_TYPE bool" chosen per kernel version. Used as a return
    type, such a name must count as a type, or the function it declares is not
    recognised as one and its body escapes the field and local renaming that
    the rest of the file gets."""
    aliases: Set[str] = set()
    for state in states:
        for item in state.items:
            if not isinstance(item, PPBlock):
                continue
            match = TYPE_ALIAS_MACRO_RE.match(item.text.rstrip("\n"))
            if match is None:
                continue
            words = match.group(2).split()
            if words and all(
                word in BASIC_TYPE_WORDS or word in SYSTEM_TYPE_NAMES for word in words
            ):
                aliases.add(match.group(1))
    return aliases


def initial_known_types(states: Sequence[FileState]) -> Set[str]:
    known_types = set(SYSTEM_TYPE_NAMES)
    known_types.update(collect_macro_type_aliases(states))
    return known_types


def build_symbol_sets(states: Sequence[FileState]) -> Tuple[Set[str], Set[str], Set[str], Set[str], Set[str]]:
    protected: Set[str] = set()
    for state in states:
        protected.update(state.protected_names)

    known_types = initial_known_types(states)
    while True:
        before = set(known_types)
        for state in states:
            analyze_file(state, known_types)
            known_types.update(state.tags)
            known_types.update(state.typedefs)
        if known_types == before:
            break

    tags: Set[str] = set()
    typedefs: Set[str] = set()
    functions: Set[str] = set()
    globals_: Set[str] = set()
    for state in states:
        tags.update(state.tags)
        typedefs.update(state.typedefs)
        functions.update(state.function_names)
        globals_.update(state.global_vars)

    # Functions a macro names by token pasting keep their spelling. For the
    # LSM hook list ("hook_##name") that gives nothing away: the list itself
    # expands to the security_hook_heads member names, which stay readable.
    prefixes, suffixes = collect_token_paste_affixes(states)
    for name in functions:
        if any(name.startswith(prefix) and name != prefix for prefix in prefixes) or any(
            name.endswith(suffix) and name != suffix for suffix in suffixes
        ):
            protected.add(name)
    return tags, typedefs, functions, globals_, protected


def stable_name(kind: str, scope: str, name: str, used: Set[str]) -> str:
    digest = hashlib.sha256(f"{kind}|{scope}|{name}".encode("utf-8")).hexdigest()
    size = 10
    while True:
        candidate = f"o_{digest[:size]}"
        if candidate not in used:
            used.add(candidate)
            return candidate
        size += 2


def make_global_mapping(
    tags: Set[str],
    typedefs: Set[str],
    functions: Set[str],
    globals_: Set[str],
    protected: Set[str],
) -> Dict[str, str]:
    mapping: Dict[str, str] = {}
    used: Set[str] = set()
    ordered: List[Tuple[str, str]] = []
    ordered.extend(("tag", name) for name in sorted(tags))
    ordered.extend(("typedef", name) for name in sorted(typedefs))
    ordered.extend(("function", name) for name in sorted(functions))
    ordered.extend(("global", name) for name in sorted(globals_))

    for kind, name in ordered:
        if name in protected or name in KEYWORDS:
            continue
        if name not in mapping:
            mapping[name] = stable_name(kind, "global", name, used)
    return mapping


def make_local_mappings(states: Sequence[FileState], protected: Set[str]) -> Dict[Tuple[str, str, str], str]:
    mapping: Dict[Tuple[str, str, str], str] = {}
    used: Set[str] = set()
    for state in states:
        for function in state.functions:
            scoped_names = sorted(function.params | function.locals)
            for name in scoped_names:
                if name in protected or name in KEYWORDS or name in function.pinned:
                    continue
                key = (state.relpath, function.name, name)
                if key not in mapping:
                    scope = f"{state.relpath}:{function.name}"
                    mapping[key] = stable_name("local", scope, name, used)
    return mapping


def collect_all_struct_fields(
    states: Sequence[FileState],
    known_types: Set[str],
) -> Dict[str, Dict[str, TypeRef]]:
    fields: Dict[str, Dict[str, TypeRef]] = {}
    for state in states:
        state_fields, _ = collect_struct_field_map(state, known_types)
        for owner, owner_fields in state_fields.items():
            fields.setdefault(owner, {}).update(owner_fields)
    return fields


MACRO_MEMBER_RE = re.compile(r"(?<!\.)(?:\.|->)\s*([A-Za-z_][A-Za-z0-9_]*)")


def collect_macro_referenced_fields(state: FileState) -> Set[str]:
    """Pin struct/union field names accessed or designated inside #define
    bodies (e.g. `.symbol = ...` or `slots[idx].orig(regs)`).

    Macro bodies stay opaque text during field renaming, so renaming those
    fields on the struct declaration alone leaves macro expansions dangling."""
    pinned: Set[str] = set()
    for item in state.items:
        if not isinstance(item, PPBlock):
            continue
        if not DEFINE_DIRECTIVE_RE.match(item.text):
            continue
        stripped = re.sub(
            r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
            " ",
            item.text,
            flags=re.S,
        )
        pinned.update(MACRO_MEMBER_RE.findall(stripped))
    return pinned


def make_field_mapping(
    struct_fields: Dict[str, Dict[str, TypeRef]],
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
    macro_mapping: Dict[str, str],
    pinned_fields: Iterable[str] = (),
) -> Dict[str, str]:
    pinned = set(pinned_fields)
    used: Set[str] = set(global_mapping.values())
    used.update(local_mapping.values())
    used.update(macro_mapping.values())
    mapping: Dict[str, str] = {}
    for owner in sorted(struct_fields):
        for field_name in sorted(struct_fields[owner]):
            if field_name in pinned:
                continue
            key = f"{owner}::{field_name}"
            mapping[key] = stable_name("field", owner, field_name, used)
    return mapping


def make_alias_mapping(
    names: Sequence[str],
    kind: str,
    used: Set[str],
) -> Dict[str, str]:
    mapping: Dict[str, str] = {}
    for name in names:
        mapping[name] = stable_name(kind, "global", name, used)
    return mapping


def is_ident_char(ch: str) -> bool:
    return ch.isalnum() or ch == "_"


def needs_space(prev_text: str, curr_text: str) -> bool:
    if not prev_text:
        return False
    if is_ident_char(prev_text[-1]) and is_ident_char(curr_text[0]):
        return True
    if prev_text[-1] == curr_text[0] and prev_text[-1] in {"+", "-", "&", "|"}:
        return True
    return False


def collect_field_macro_member_positions(state: FileState) -> Set[int]:
    """Code-index positions of the bare struct-member-name argument of a field
    macro (list_for_each_entry, container_of, ...).

    Those arguments are field references, not variables, and are resolved later
    by rewrite_final_state against the owning struct. The per-file rename pass
    must leave them untouched so the original field name survives for that
    lookup - otherwise, when the member name happens to collide with a local
    (e.g. a callback whose parameter shares the member's name in
    container_of(param, struct T, param)), the pass rewrites the field argument
    as the local and the flattened module no longer compiles."""
    positions: Set[int] = set()
    tokens = state.code_tokens
    idx = 0
    while idx + 1 < len(tokens):
        token = tokens[idx]
        spec = FIELD_MACRO_SIGNATURES.get(token.text)
        if spec is None:
            spec = TYPE_OWNER_FIELD_MACRO_SIGNATURES.get(token.text)
        if token.kind != "ident" or spec is None or tokens[idx + 1].text != "(":
            idx += 1
            continue
        close_idx = find_matching(tokens, idx + 1, "(", ")")
        args = split_top_level(tokens[idx + 2 : close_idx], ",")
        member_arg_idx = spec[1]
        if len(args) > member_arg_idx:
            member_tokens = args[member_arg_idx]
            if len(member_tokens) == 1 and member_tokens[0].kind == "ident":
                positions.add(member_tokens[0].code_index)
        idx = close_idx + 1
    return positions


def rewrite_file(
    state: FileState,
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
) -> str:
    function_ranges = sorted(state.functions, key=lambda item: item.body_start)
    field_macro_member_positions = collect_field_macro_member_positions(state)
    current_function: Optional[FunctionInfo] = None
    next_idx = 0
    out_parts: List[str] = []
    prev_code = ""
    prev_token_text = ""
    paren_depth = 0
    bracket_depth = 0

    def token_in_scope(function: FunctionInfo, code_index: int) -> bool:
        for start, end in function.scope_ranges:
            if start <= code_index <= end:
                return True
        return False

    def append_code(text: str) -> None:
        nonlocal prev_code
        if needs_space(prev_code, text):
            out_parts.append(" ")
        out_parts.append(text)
        prev_code = text

    for item in state.items:
        if isinstance(item, PPBlock):
            if out_parts and not out_parts[-1].endswith("\n"):
                out_parts.append("\n")
            out_parts.append(item.text.rstrip("\n"))
            out_parts.append("\n")
            prev_code = ""
            continue

        token = item
        while next_idx < len(function_ranges) and token.code_index > function_ranges[next_idx].body_end:
            if current_function is function_ranges[next_idx]:
                current_function = None
            next_idx += 1

        if current_function is not None and not token_in_scope(current_function, token.code_index):
            current_function = None

        if next_idx < len(function_ranges):
            candidate = function_ranges[next_idx]
            if token_in_scope(candidate, token.code_index):
                current_function = candidate
            elif token.code_index < candidate.body_start:
                current_function = None

        text = token.text
        if token.kind == "ident" and token.code_index in field_macro_member_positions:
            # A field-macro member argument: keep the original field name so
            # rewrite_final_state can resolve it against the owning struct.
            pass
        elif token.kind == "ident":
            is_member_context = prev_token_text in {".", "->"}
            is_tag_context = prev_token_text in {"struct", "union", "enum"}
            if not is_member_context and current_function is not None and not is_tag_context:
                local_key = (state.relpath, current_function.name, text)
                if text in current_function.pinned:
                    pass
                elif local_key in local_mapping:
                    text = local_mapping[local_key]
                elif text in global_mapping:
                    text = global_mapping[text]
            elif not is_member_context and text in global_mapping:
                text = global_mapping[text]

        append_code(text)
        prev_token_text = token.text
        if token.text == "(":
            paren_depth += 1
        elif token.text == ")":
            paren_depth -= 1
        elif token.text == "[":
            bracket_depth += 1
        elif token.text == "]":
            bracket_depth -= 1

        if token.text == "{" or token.text == "}":
            out_parts.append("\n")
            prev_code = ""
        elif token.text == ";" and paren_depth == 0 and bracket_depth == 0:
            out_parts.append("\n")
            prev_code = ""

    rendered = "".join(out_parts)
    if not rendered.endswith("\n"):
        rendered += "\n"
    return rendered


def normalize_error_directives(text: str) -> str:
    lines: List[str] = []
    for line in text.splitlines(keepends=True):
        kind, _ = parse_pp_directive(line)
        if kind == "error":
            lines.append('#error "unsupported kernel"\n')
            continue
        lines.append(line)
    return "".join(lines)


def collect_alias_targets(state: FileState) -> Tuple[List[str], List[str]]:
    api_names: Set[str] = set()
    const_names: Set[str] = set()
    prev_token_text = ""
    for item in state.items:
        if isinstance(item, PPBlock):
            prev_token_text = ""
            continue
        token = item
        if token.kind == "ident" and prev_token_text not in {".", "->", "struct", "union", "enum"}:
            if token.text in API_ALIAS_ALLOWLIST:
                api_names.add(token.text)
            if token.text in CONST_ALIAS_ALLOWLIST:
                const_names.add(token.text)
        prev_token_text = token.text
    return sorted(api_names), sorted(const_names)


def iter_string_atoms(literal: str) -> List[str]:
    atoms: List[str] = []
    idx = 1
    while idx < len(literal) - 1:
        if literal[idx] == "\\":
            end = idx + 2
            if end <= len(literal) - 1 and literal[idx + 1] == "x":
                while end < len(literal) - 1 and literal[end] in "0123456789abcdefABCDEF":
                    end += 1
            elif end <= len(literal) - 1 and literal[idx + 1].isdigit():
                while (
                    end < len(literal) - 1
                    and end - idx < 4
                    and literal[end].isdigit()
                ):
                    end += 1
            atoms.append(literal[idx:end])
            idx = end
            continue
        atoms.append(literal[idx])
        idx += 1
    return atoms


def split_string_literal(literal: str) -> str:
    content = literal[1:-1]
    if len(content) < 4 or not re.search(r"[A-Za-z0-9_]", content):
        return literal

    atoms = iter_string_atoms(literal)
    if len(atoms) < 4:
        return literal

    parts: List[str] = []
    chunk: List[str] = []
    for atom in atoms:
        chunk.append(atom)
        if len(chunk) >= 3:
            parts.append('"' + "".join(chunk) + '"')
            chunk = []
    if chunk:
        parts.append('"' + "".join(chunk) + '"')
    return " ".join(parts)


def translate_field_mapping(
    field_mapping: Dict[str, str],
    global_mapping: Dict[str, str],
) -> Dict[str, str]:
    translated: Dict[str, str] = {}
    for key, value in field_mapping.items():
        owner, field_name = key.rsplit("::", 1)
        kind, name = owner.split(" ", 1)
        translated_owner = make_owner_key(kind, global_mapping.get(name, name))
        translated[f"{translated_owner}::{field_name}"] = value
    return translated


def inject_alias_definitions(
    text: str,
    api_aliases: Dict[str, str],
    const_aliases: Dict[str, str],
) -> str:
    if not api_aliases and not const_aliases:
        return text

    alias_lines = [f"#define {alias} {name}\n" for name, alias in sorted(api_aliases.items())]
    alias_lines.extend(f"#define {alias} {name}\n" for name, alias in sorted(const_aliases.items()))
    alias_block = "".join(alias_lines)

    lines = text.splitlines(keepends=True)
    insert_idx = 0
    while insert_idx < len(lines):
        kind, _ = parse_pp_directive(lines[insert_idx])
        if kind == "include":
            insert_idx += 1
            continue
        if kind in {"if", "ifdef", "ifndef"}:
            block, next_idx = collect_conditional_block(lines, insert_idx)
            if is_include_only_block(block):
                insert_idx = next_idx
                continue
        break

    prefix = "".join(lines[:insert_idx])
    suffix = "".join(lines[insert_idx:])
    out = prefix
    if out and not out.endswith("\n\n"):
        out += "\n"
    out += alias_block
    if suffix and not out.endswith("\n\n"):
        out += "\n"
    out += suffix
    return out


def infer_expression_type_ending_at(
    state: FileState,
    current_function: Optional[FunctionInfo],
    function_returns: Dict[str, TypeRef],
    field_types: Dict[str, Dict[str, TypeRef]],
    end_idx: int,
    cache: Dict[Tuple[str, int], TypeRef],
) -> TypeRef:
    scope_name = current_function.name if current_function is not None else ""
    key = (scope_name, end_idx)
    if key in cache:
        return cache[key]
    if end_idx < 0:
        return TypeRef()

    tokens = state.code_tokens
    index_ops = 0
    while end_idx >= 0 and tokens[end_idx].text == "]":
        try:
            open_idx = find_matching_reverse(tokens, end_idx, "[", "]")
        except ValueError:
            cache[key] = TypeRef()
            return cache[key]
        end_idx = open_idx - 1
        index_ops += 1
    if end_idx < 0:
        cache[key] = TypeRef()
        return cache[key]

    token = tokens[end_idx]
    result = TypeRef()
    if token.kind == "ident":
        if end_idx > 0 and tokens[end_idx - 1].text in {".", "->"}:
            operator = tokens[end_idx - 1].text
            base_type = infer_expression_type_ending_at(
                state,
                current_function,
                function_returns,
                field_types,
                end_idx - 2,
                cache,
            )
            owner = owner_from_type(base_type, operator)
            if owner is not None:
                result = field_types.get(owner, {}).get(token.text, TypeRef())
        else:
            result = lookup_symbol_type(state, current_function, token.text, end_idx)
    elif token.text == ")":
        try:
            open_idx = find_matching_reverse(tokens, end_idx, "(", ")")
        except ValueError:
            cache[key] = TypeRef()
            return cache[key]
        if open_idx > 0 and tokens[open_idx - 1].kind == "ident":
            result = function_returns.get(tokens[open_idx - 1].text, TypeRef())
        elif open_idx + 1 <= end_idx - 1:
            result = infer_expression_type_ending_at(
                state,
                current_function,
                function_returns,
                field_types,
                end_idx - 1,
                cache,
            )

    if index_ops > 0 and result.pointer_depth > 0:
        depth = max(result.pointer_depth - index_ops, 0)
        result = TypeRef(result.base_kind, result.base_name, depth)

    cache[key] = result
    return result


def collect_macro_field_argument_positions(
    state: FileState,
    function_returns: Dict[str, TypeRef],
    field_types: Dict[str, Dict[str, TypeRef]],
    known_types: Set[str],
) -> Dict[int, str]:
    positions: Dict[int, str] = {}
    cache: Dict[Tuple[str, int], TypeRef] = {}
    tokens = state.code_tokens
    idx = 0
    while idx + 1 < len(tokens):
        token = tokens[idx]
        spec = FIELD_MACRO_SIGNATURES.get(token.text)
        type_spec = TYPE_OWNER_FIELD_MACRO_SIGNATURES.get(token.text)
        if (
            token.kind != "ident"
            or (spec is None and type_spec is None)
            or tokens[idx + 1].text != "("
        ):
            idx += 1
            continue
        close_idx = find_matching(tokens, idx + 1, "(", ")")
        args = split_top_level(tokens[idx + 2 : close_idx], ",")
        owner_arg_idx, member_arg_idx = spec if spec is not None else type_spec
        if len(args) <= max(owner_arg_idx, member_arg_idx):
            idx = close_idx + 1
            continue

        member_tokens = args[member_arg_idx]
        owner_tokens = args[owner_arg_idx]
        if len(member_tokens) != 1 or member_tokens[0].kind != "ident" or not owner_tokens:
            idx = close_idx + 1
            continue

        # container_of and friends name the owner as a type token sequence
        # ("struct X"); parse it directly rather than inferring an expression's
        # type.
        if type_spec is not None:
            owner_type = parse_type_prefix(owner_tokens, known_types)
            owner = owner_from_iterator_type(owner_type)
            if owner is not None:
                positions[member_tokens[0].code_index] = owner
            idx = close_idx + 1
            continue

        current_function = find_function_for_code_index(state.functions, token.code_index)
        owner_type = infer_expression_type_ending_at(
            state,
            current_function,
            function_returns,
            field_types,
            owner_tokens[-1].code_index,
            cache,
        )
        owner = owner_from_iterator_type(owner_type)
        if owner is not None:
            positions[member_tokens[0].code_index] = owner
        idx = close_idx + 1
    return positions


def collect_designated_initializer_positions(
    state: FileState,
    known_types: Set[str],
    field_types: Dict[str, Dict[str, TypeRef]],
) -> Dict[int, Tuple[str, str]]:
    """Map each C99 designated-initializer designator token (the "X" in "{ .X = ... }")
    to (owner_key, field_name).

    A designator has no preceding expression, so the "." / "->" member-access inference
    in rewrite_final_state cannot resolve its owner; left alone the designator keeps the
    original field name while the struct's member *declaration* is renamed, which is
    exactly the mismatch that breaks compilation. The owner is taken from the type of the
    object being initialized ("T v = { ... }") and propagated into nested
    ".member = { ... }" initializers. Positional and array-index ("[i] =") initializers
    are best-effort: when the owner cannot be determined the designator is left untouched,
    which is safe (the lookup simply falls back to the original name)."""
    positions: Dict[int, Tuple[str, str]] = {}
    tokens = state.code_tokens
    n = len(tokens)
    owner_stack: List[TypeRef] = []  # owner TypeRef for each open initializer brace
    stmt_start = 0  # index where the current declaration/element head begins
    paren = bracket = 0
    idx = 0

    def head_type(head: List[Token]) -> TypeRef:
        entries = extract_declared_entries(head + [Token("punct", ";")], known_types)
        return entries[-1].type_ref if entries else TypeRef()

    while idx < n:
        text = tokens[idx].text
        if text == "(":
            paren += 1
        elif text == ")":
            paren -= 1
        elif text == "[":
            bracket += 1
        elif text == "]":
            bracket -= 1
        elif text == "{":
            owner = TypeRef()
            if idx > 0 and tokens[idx - 1].text == "=":
                head = list(tokens[stmt_start : idx - 1])
                if head and head[-1].text == "]":
                    owner = TypeRef()  # array element: element type unknown here
                elif len(head) >= 2 and head[-2].text == ".":
                    # nested struct member: "<parent owner> ... .member = {"
                    parent = owner_from_type(owner_stack[-1], ".") if owner_stack else None
                    if parent is not None:
                        owner = field_types.get(parent, {}).get(head[-1].text, TypeRef())
                else:
                    owner = head_type(head)
            owner_stack.append(owner)
            stmt_start = idx + 1
            idx += 1
            continue
        elif text == "}":
            if owner_stack:
                owner_stack.pop()
            stmt_start = idx + 1
            idx += 1
            continue

        if text == ";" and paren == 0 and bracket == 0:
            stmt_start = idx + 1
        elif text == "," and paren == 0 and bracket == 0 and owner_stack:
            stmt_start = idx + 1  # initializer element separator
        elif text == "." and idx + 1 < n and tokens[idx + 1].kind == "ident":
            prev = tokens[idx - 1].text if idx > 0 else ""
            if prev in {"{", ","} and owner_stack:
                owner_key = owner_from_type(owner_stack[-1], ".")
                if owner_key is not None:
                    field_token = tokens[idx + 1]
                    if field_token.text in field_types.get(owner_key, {}):
                        positions[field_token.code_index] = (owner_key, field_token.text)
            idx += 2  # skip the "." and the designator ident
            continue
        idx += 1
    return positions


def rewrite_final_state(
    state: FileState,
    field_mapping: Dict[str, str],
    api_aliases: Dict[str, str],
    const_aliases: Dict[str, str],
) -> str:
    known_types = initial_known_types([state])
    while True:
        before = set(known_types)
        analyze_file(state, known_types)
        known_types.update(state.tags)
        known_types.update(state.typedefs)
        if known_types == before:
            break

    field_types, field_decl_positions = collect_struct_field_map(state, known_types)
    function_returns = build_function_return_map([state])
    macro_field_positions = collect_macro_field_argument_positions(
        state,
        function_returns,
        field_types,
        known_types,
    )
    designated_field_positions = collect_designated_initializer_positions(
        state,
        known_types,
        field_types,
    )
    alias_mapping = dict(api_aliases)
    alias_mapping.update(const_aliases)
    translated_field_mapping = field_mapping

    function_ranges = sorted(state.functions, key=lambda item: item.body_start)
    current_function: Optional[FunctionInfo] = None
    next_idx = 0
    out_parts: List[str] = []
    prev_code = ""
    prev_token_text = ""
    paren_depth = 0
    bracket_depth = 0
    type_cache: Dict[Tuple[str, int], TypeRef] = {}

    def token_in_scope(function: FunctionInfo, code_index: int) -> bool:
        for start, end in function.scope_ranges:
            if start <= code_index <= end:
                return True
        return False

    def append_code(text: str) -> None:
        nonlocal prev_code
        if needs_space(prev_code, text):
            out_parts.append(" ")
        out_parts.append(text)
        prev_code = text

    for item in state.items:
        if isinstance(item, PPBlock):
            if out_parts and not out_parts[-1].endswith("\n"):
                out_parts.append("\n")
            out_parts.append(item.text.rstrip("\n"))
            out_parts.append("\n")
            prev_code = ""
            prev_token_text = ""
            continue

        token = item
        while next_idx < len(function_ranges) and token.code_index > function_ranges[next_idx].body_end:
            if current_function is function_ranges[next_idx]:
                current_function = None
            next_idx += 1

        if current_function is not None and not token_in_scope(current_function, token.code_index):
            current_function = None

        if next_idx < len(function_ranges):
            candidate = function_ranges[next_idx]
            if token_in_scope(candidate, token.code_index):
                current_function = candidate
            elif token.code_index < candidate.body_start:
                current_function = None

        text = token.text
        if token.kind == "ident":
            owner_field = field_decl_positions.get(token.code_index)
            if owner_field is not None:
                owner, field_name = owner_field
                text = translated_field_mapping.get(f"{owner}::{field_name}", text)
            elif token.code_index in macro_field_positions:
                owner = macro_field_positions[token.code_index]
                text = translated_field_mapping.get(f"{owner}::{token.text}", text)
            elif token.code_index in designated_field_positions:
                owner, field_name = designated_field_positions[token.code_index]
                text = translated_field_mapping.get(f"{owner}::{field_name}", text)
            elif prev_token_text in {".", "->"}:
                owner_type = infer_expression_type_ending_at(
                    state,
                    current_function,
                    function_returns,
                    field_types,
                    token.code_index - 2,
                    type_cache,
                )
                owner = owner_from_type(owner_type, prev_token_text)
                if owner is not None:
                    text = translated_field_mapping.get(f"{owner}::{token.text}", text)
            elif prev_token_text not in {"struct", "union", "enum"} and token.text in alias_mapping:
                text = alias_mapping[token.text]
        elif token.kind == "string":
            text = split_string_literal(text)

        append_code(text)
        prev_token_text = token.text
        if token.text == "(":
            paren_depth += 1
        elif token.text == ")":
            paren_depth -= 1
        elif token.text == "[":
            bracket_depth += 1
        elif token.text == "]":
            bracket_depth -= 1

        if token.text == "{" or token.text == "}":
            out_parts.append("\n")
            prev_code = ""
        elif token.text == ";" and paren_depth == 0 and bracket_depth == 0:
            out_parts.append("\n")
            prev_code = ""

    rendered = "".join(out_parts)
    rendered = rendered.replace("}\n;", "};\n")
    if not rendered.endswith("\n"):
        rendered += "\n"
    return rendered


def write_mapping(
    map_path: Path,
    states: Sequence[FileState],
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
    macro_mapping: Dict[str, str],
    field_mapping: Dict[str, str],
    api_aliases: Dict[str, str],
    const_aliases: Dict[str, str],
    top_includes: Sequence[str],
    bundle_sources: Sequence[str],
    flattened_headers: Sequence[str],
    output_file: str,
) -> None:
    payload = {
        "global": {key: global_mapping[key] for key in sorted(global_mapping)},
        "local": {
            "::".join(key): local_mapping[key]
            for key in sorted(local_mapping)
        },
        "macro_mapping": {key: macro_mapping[key] for key in sorted(macro_mapping)},
        "field_mapping": {key: field_mapping[key] for key in sorted(field_mapping)},
        "api_aliases": {key: api_aliases[key] for key in sorted(api_aliases)},
        "const_aliases": {key: const_aliases[key] for key in sorted(const_aliases)},
        "files": [state.relpath for state in states],
    }
    if top_includes:
        payload["top_includes"] = list(top_includes)
    if bundle_sources:
        payload["bundle_sources"] = list(bundle_sources)
    if flattened_headers:
        payload["flattened_headers"] = list(flattened_headers)
    if output_file:
        payload["output_file"] = output_file
    map_path.parent.mkdir(parents=True, exist_ok=True)
    map_path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def copy_check_sources(src_dir: Path, temp_src_dir: Path) -> None:
    for path in sorted(src_dir.rglob("*")):
        rel = path.relative_to(src_dir)
        target = temp_src_dir / rel
        if path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
            continue
        if not path.is_file() or path.suffix not in {".c", ".h"}:
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)


def run_rewrite_pipeline(
    src_dir: Path,
    states: Sequence[FileState],
    global_mapping: Dict[str, str],
    local_mapping: Dict[Tuple[str, str, str], str],
    struct_fields: Dict[str, Dict[str, TypeRef]],
    bundle_sources: Sequence[str],
    flattened_headers: Sequence[str],
    output_file: str,
) -> Tuple[Dict[str, str], List[str], Dict[str, str], Dict[str, str], Dict[str, str]]:
    for state in states:
        rewritten = rewrite_file(state, global_mapping, local_mapping)
        state.path.write_text(rewritten, encoding="utf-8")

    flatten_to_single_c(src_dir, flattened_headers, bundle_sources, output_file)
    return postprocess_flattened_output(
        src_dir / output_file,
        global_mapping,
        local_mapping,
        struct_fields,
    )


def process(
    src_dir: Path,
    map_path: Optional[Path],
    check_only: bool,
    bundle_sources: Sequence[str],
    flattened_headers: Sequence[str],
    output_file: str,
) -> None:
    resolved_bundle_sources = resolve_bundle_sources(src_dir, bundle_sources)
    resolved_flattened_headers = resolve_flatten_headers(src_dir, flattened_headers)

    if check_only:
        with tempfile.TemporaryDirectory(prefix="trammel-obfuscate-check.") as tmp_dir:
            temp_src_dir = Path(tmp_dir) / "src"
            temp_src_dir.mkdir(parents=True, exist_ok=True)
            copy_check_sources(src_dir, temp_src_dir)
            temp_states = collect_states(temp_src_dir)
            tags, typedefs, functions, globals_, protected = build_symbol_sets(temp_states)
            global_mapping = make_global_mapping(tags, typedefs, functions, globals_, protected)
            local_mapping = make_local_mappings(temp_states, protected)
            known_types = initial_known_types(temp_states)
            known_types.update(tags)
            known_types.update(typedefs)
            struct_fields = collect_all_struct_fields(temp_states, known_types)
            macro_mapping, top_includes, field_mapping, api_aliases, const_aliases = run_rewrite_pipeline(
                temp_src_dir,
                temp_states,
                global_mapping,
                local_mapping,
                struct_fields,
                resolved_bundle_sources,
                resolved_flattened_headers,
                output_file,
            )
        print(
            json.dumps(
                {
                    "files": len(temp_states),
                    "global_symbols": len(global_mapping),
                    "local_symbols": len(local_mapping),
                    "macro_symbols": len(macro_mapping),
                    "field_symbols": len(field_mapping),
                    "api_aliases": len(api_aliases),
                    "const_aliases": len(const_aliases),
                    "bundle_sources": resolved_bundle_sources,
                    "flattened_headers": resolved_flattened_headers,
                    "top_includes": top_includes,
                    "output_file": output_file,
                },
                sort_keys=True,
            )
        )
        return

    if map_path is None:
        fail("--map-path is required unless --check is used")

    states = collect_states(src_dir)
    tags, typedefs, functions, globals_, protected = build_symbol_sets(states)
    global_mapping = make_global_mapping(tags, typedefs, functions, globals_, protected)
    local_mapping = make_local_mappings(states, protected)
    known_types = initial_known_types(states)
    known_types.update(tags)
    known_types.update(typedefs)
    struct_fields = collect_all_struct_fields(states, known_types)
    macro_mapping, top_includes, field_mapping, api_aliases, const_aliases = run_rewrite_pipeline(
        src_dir,
        states,
        global_mapping,
        local_mapping,
        struct_fields,
        resolved_bundle_sources,
        resolved_flattened_headers,
        output_file,
    )
    write_mapping(
        map_path,
        states,
        global_mapping,
        local_mapping,
        macro_mapping,
        field_mapping,
        api_aliases,
        const_aliases,
        top_includes,
        resolved_bundle_sources,
        resolved_flattened_headers,
        output_file,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description="Obfuscate staged trammel DKMS sources.")
    parser.add_argument("--src-dir", required=True, help="Directory containing staged trammel sources.")
    parser.add_argument("--map-path", help="Path to write the obfuscation mapping JSON.")
    parser.add_argument("--check", action="store_true", help="Validate tokenization and mapping without rewriting files.")
    parser.add_argument(
        "--bundle-source",
        action="append",
        default=[],
        help="Relative staged source file name that will later be bundled into trammel.c.",
    )
    parser.add_argument(
        "--flatten-header",
        action="append",
        default=[],
        help="Relative staged header file name that will be flattened into the final trammel.c.",
    )
    parser.add_argument(
        "--output-file",
        default="trammel.c",
        help="Final bundled source file name written under --src-dir.",
    )
    args = parser.parse_args()

    src_dir = Path(args.src_dir).resolve()
    if not src_dir.is_dir():
        fail(f"source directory not found: {src_dir}")

    map_path = Path(args.map_path).resolve() if args.map_path else None
    process(
        src_dir,
        map_path,
        args.check,
        args.bundle_source,
        args.flatten_header,
        args.output_file,
    )


if __name__ == "__main__":
    main()
