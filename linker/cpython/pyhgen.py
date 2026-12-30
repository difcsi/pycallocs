#!/usr/bin/env python3
"""Generate C ``*.py.h`` stub headers from the type hints in Python sources.

LinkPy links C against Python by reflecting on C function/struct types and
generating marshalling shims. The C side of that contract is a ``<mod>.py.h``
header declaring the ``extern`` functions (and any ``struct`` types they use).
Those headers used to be written by hand; this tool derives them from the type
hints already present in the corresponding ``<mod>.py`` sources.

For every ``<mod>.py`` under ``--src``:

  * if ``--hand/<mod>.py.h`` exists, it is copied verbatim into ``--out``
    (a hand-written header always wins and is never parsed), otherwise
  * the module is parsed with the stdlib ``ast`` and a header is emitted to
    ``--out/<mod>.py.h``.

The C-side rendering (struct ordering, ``extern`` emission, ``<stdbool.h>``) is
shared with the Lua generator via ``tools/linktypes.py``; this file is the thin
Python layer that maps Python annotations to C types. If a module needs a header
but its signatures are not fully annotated (or use a type we cannot map to C),
generation fails with a precise message naming the offending
function/parameter/field, rather than letting a later build step fail opaquely.

``--module <file> [-I <dir>]... --out <header>`` is for ``linkpytypes``: the header
of one module that a program opens with ``dlopen``. A hint from another module is a
typedef of that name in the program's ``<module>.py.h``, looked up in the ``-I``
directories, and names without a C type are left out with a message.
"""

import argparse
import ast
import os
import shlex
import shutil
import site
import subprocess
import sys

# The tools' own modules: linktypes (the shared vocabulary/model module) is in
# ../common, and neither directory need be on sys.path.
_HERE = os.path.dirname(os.path.realpath(__file__))
# Where Python finds modules. linkpytypes runs this with -I, so that nothing in there
# is imported here.
PYTHON_PATH = [*filter(None, os.environ.get("PYTHONPATH", "").split(os.pathsep)),
               *(d for d in sys.path if os.path.realpath(d or ".") != _HERE),
               site.getusersitepackages()]
sys.path[:0] = [_HERE, os.path.join(_HERE, "..", "common")]

import linktypes
import pyhints
from linktypes import UnsupportedType

# Python annotation -> C type, for the scalars marshalled by PyObject_to_T /
# T_to_PyObject in the repo-root common/pycpputils.hpp. CPython floats are C
# doubles. ``str``
# crosses as a C string; ``None`` is only meaningful as a (void) return.
SCALAR_C_TYPES = {
    "int": "int",
    "float": "double",
    "bool": "bool",
    "str": "const char *",
}
NONE_NAMES = {"None"}


def _name_of(node):
    """Return the identifier for a bare-name annotation node, else None.

    Handles the two ways ``None`` shows up as an annotation: ``ast.Name`` (older
    grammars) and ``ast.Constant(None)``.
    """
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Constant) and node.value is None:
        return "None"
    return None


def _scalar_or_struct(node, classes, where):
    """Resolve an annotation node to a C type spelling.

    ``classes`` maps class name -> ClassDef for the structs defined in this
    module. A class reference resolves to ``struct <Name>`` and the name is
    returned alongside so the caller can mark the struct as used.

    Returns ``(c_type, referenced_class_name_or_None)``.
    Raises UnsupportedType (with ``where`` for context) if it cannot be mapped.
    """
    name = _name_of(node)
    if name is None:
        raise UnsupportedType(
            f"{where}: unsupported type annotation "
            f"`{ast.unparse(node)}` (only int/float/bool/str and local "
            f"classes are supported)")
    if name in SCALAR_C_TYPES:
        return SCALAR_C_TYPES[name], None
    if name in classes:
        return f"struct {name}", name
    if name in NONE_NAMES:
        raise UnsupportedType(f"{where}: `None` is only valid as a return type")
    raise UnsupportedType(
        f"{where}: unknown type `{name}` (not a builtin scalar or a class "
        f"defined in this module)")


def _struct_fields(cls, classes):
    """Return [(c_type, field_name, referenced_class_or_None), ...] for a class.

    Fields are the annotated class-body assignments (``a: int``), in source
    order. A class with no annotated fields cannot be a struct.
    """
    fields = []
    for stmt in cls.body:
        if isinstance(stmt, ast.AnnAssign) and isinstance(stmt.target, ast.Name):
            field = stmt.target.id
            c_type, ref = _scalar_or_struct(
                stmt.annotation, classes, f"field `{cls.name}.{field}`")
            fields.append((c_type, field, ref))
    if not fields:
        raise UnsupportedType(
            f"class `{cls.name}` has no annotated fields, so it cannot be "
            f"emitted as a C struct (annotate them, e.g. `a: int`)")
    return fields


def _function_signature(fn, classes):
    """Resolve a FunctionDef to (return_c_type, [(c_type, name), ...], used_classes).

    Requires the return and every parameter to be annotated.
    """
    used = set()
    args = fn.args
    if (args.vararg or args.kwarg or args.posonlyargs or args.kwonlyargs):
        raise UnsupportedType(
            f"function `{fn.name}`: only plain positional parameters are "
            f"supported (no *args/**kwargs/keyword-only/positional-only)")

    params = []
    for a in args.args:
        if a.annotation is None:
            raise UnsupportedType(
                f"function `{fn.name}`: parameter `{a.arg}` has no type hint")
        c_type, ref = _scalar_or_struct(
            a.annotation, classes, f"parameter `{fn.name}({a.arg})`")
        if ref:
            used.add(ref)
        params.append((c_type, a.arg))

    if fn.returns is None:
        raise UnsupportedType(
            f"function `{fn.name}`: missing return type hint "
            f"(use `-> None` for void)")
    ret_name = _name_of(fn.returns)
    if ret_name in NONE_NAMES:
        ret_c_type = "void"
    else:
        ret_c_type, ref = _scalar_or_struct(
            fn.returns, classes, f"return type of `{fn.name}`")
        if ref:
            used.add(ref)

    return ret_c_type, params, used


def generate_header(py_path):
    """Parse a .py file and return the text of its .py.h header.

    Raises UnsupportedType with a user-facing message if it cannot be generated.
    """
    with open(py_path, "r") as f:
        source = f.read()
    tree = ast.parse(source, filename=py_path)

    classes = {n.name: n for n in tree.body if isinstance(n, ast.ClassDef)}
    functions = [n for n in tree.body if isinstance(n, ast.FunctionDef)]

    if not functions:
        raise UnsupportedType(
            f"{os.path.basename(py_path)} defines no top-level functions to "
            f"export")

    fns = []           # (name, ret_c_type, [(c_type, argname)]) in source order
    used_classes = set()
    for fn in functions:
        ret_c_type, params, used = _function_signature(fn, classes)
        used_classes |= used
        fns.append((fn.name, ret_c_type, params))

    # Resolve every used struct (and its transitive dependencies) to fields.
    struct_table = {}
    def add_struct(name):
        if name in struct_table:
            return
        fields = _struct_fields(classes[name], classes)
        struct_table[name] = fields
        for _c, _f, ref in fields:
            if ref:
                add_struct(ref)
    for name in used_classes:
        add_struct(name)

    ordered = linktypes.order_structs(used_classes, struct_table)
    structs = [(name, [(t, f) for t, f, _ in struct_table[name]])
               for name in ordered]

    return linktypes.render_header(
        "pyhgen.py", os.path.basename(py_path), fns, structs)


class Program:
    """The headers of the program that will open the module."""

    def __init__(self, dirs):
        self.dirs = dirs
        self._kinds = {}

    def compiles(self, code):
        """The compiler's errors, "" if there are none."""
        cc = shlex.split(os.environ.get("CC") or "cc")
        dirs = [arg for d in self.dirs for arg in ("-I", d)]
        done = subprocess.run([*cc, *dirs, "-w", "-fsyntax-only", "-x", "c", "-"],
                              input=code, stderr=subprocess.PIPE,
                              encoding="utf-8", errors="surrogateescape")
        return done.stderr or "failed" if done.returncode else ""

    def header(self, module):
        for d in self.dirs:
            path = os.path.join(d, f"{module}.py.h")
            if os.path.isfile(path):
                return path
        return None

    def kind(self, path, name):
        """"function" or "type" for a typedef, None if there is none."""
        if (path, name) not in self._kinds:
            include = _includes([path])
            errors = self.compiles(include)
            if errors:
                raise SystemExit(f"{errors}linkpytypes: {path} does not compile")
            kind = None
            # Only a typedef, no word of C, can be the name of something else in a block.
            if not self.compiles(f"{include}typedef {name} linkpy_probe;\n"
                                 f"void linkpy_probe_name(void) {{ int {name} = 0; }}\n"):
                # As a parameter, only a function is the same as a pointer to it.
                same = f"void linkpy_probe({name}); void linkpy_probe({name} *);\n"
                kind = "type" if self.compiles(include + same) else "function"
            self._kinds[path, name] = kind
        return self._kinds[path, name]

    def defines(self, includes, struct):
        """Whether these headers define the struct."""
        key = (*dict.fromkeys(includes), struct)
        if key not in self._kinds:
            self._kinds[key] = not self.compiles(
                _includes(includes) + f"char linkpy_probe[sizeof(struct {struct})];\n")
        return self._kinds[key]

    def has_members(self, includes, struct, members):
        """Whether the struct that they define has these members, [(c_type, name)]."""
        ours = " ".join(f"{t} {name};" for t, name in members)
        same = "".join(f"""
            && __builtin_offsetof(struct {struct}, {name})
                == __builtin_offsetof(struct linkpy_probe, {name})
            && __builtin_types_compatible_p(__typeof__(((struct {struct} *) 0)->{name}),
                                            __typeof__(((struct linkpy_probe *) 0)->{name}))"""
                       for _, name in members)
        return not self.compiles(
            f"#include <stdbool.h>\n{_includes(includes)}struct linkpy_probe {{ {ours} }};\n"
            f"_Static_assert(sizeof(struct {struct}) == sizeof(struct linkpy_probe){same}, \"\");\n")


def _includes(paths):
    return "".join(f'#include "{path}"\n' for path in dict.fromkeys(paths))


class ModuleHeader:
    """The C declarations for the names of one module, from their hints."""

    def __init__(self, module, program):
        self.module = module
        self.program = program
        above = os.path.dirname(module.path)
        while os.path.isfile(os.path.join(above, "__init__.py")):
            above = os.path.dirname(above)
        self.sources = pyhints.Sources([above, *PYTHON_PATH])
        self.structs = {}    # class -> [(c_type, field, class or None), ...]
        self.functions = []  # (name, C result, [(c_type, "")], classes, includes)
        self.variables = []  # (name, c_type, includes)
        self.skipped = []    # (name, why)
        self.data = []       # the same, for variables that need no type

    def named(self, node):
        """(header, name) for a hint from a module that the program has a header
        for, else None."""
        try:
            node = pyhints.unquoted(node)
        except SyntaxError:
            return None
        for what in self.module.origins(node):
            module, _, name = what.rpartition(".")
            path = self.program.header(module)
            if path:
                return path, name
        return None

    def typedef(self, node):
        """(c_type, kind, header) for a hint from another module, else None."""
        found = self.named(node)
        if found is None:
            for origin in self.module.origins(node)[:1]:
                module, _, name = origin.rpartition(".")
                if module in pyhints.OWN:
                    break
                raise UnsupportedType(f"no {module}.py.h for '{name}'")
            return None
        path, name = found
        kind = self.program.kind(path, name)
        if kind is None:
            raise UnsupportedType(f"{path} has no typedef '{name}'")
        return name, kind, path

    def c_type(self, node, classes, includes):
        """The C type of a parameter, a member or a result."""
        node = pyhints.unquoted(node)
        name = _name_of(node)
        if name and self.module.class_(name):
            self.add_struct(name, includes)
            classes.add(name)
            return f"struct {name}"
        typedef = self.typedef(node)
        if typedef is not None:
            c_type, kind, path = typedef
            includes.append(path)
            return f"{c_type} *" if kind == "function" else c_type
        if name in SCALAR_C_TYPES:
            return SCALAR_C_TYPES[name]
        raise UnsupportedType(f"'{ast.unparse(node)}' has no C type")

    def members(self, name):
        """The members of a class and its bases that have hints, {name: hint}."""
        found = {}
        for base in self.module.class_(name).bases:
            origin = base.value if isinstance(base, ast.Subscript) else base
            if _name_of(origin) and self.module.class_(_name_of(origin)):
                found.update(self.members(_name_of(origin)))
            elif _name_of(origin) != "object" and \
                    self.module.origins(origin) != ["typing.Generic"]:
                raise UnsupportedType(f"its base '{ast.unparse(base)}' is no class of "
                                      f"this module")
        for s in self.module.class_(name).body:
            if isinstance(s, ast.AnnAssign) and isinstance(s.target, ast.Name):
                hint = pyhints.unquoted(s.annotation)
                if isinstance(hint, ast.Subscript):
                    hint = hint.value
                if self.module.origins(hint) != ["typing.ClassVar"]:
                    found[s.target.id] = s.annotation
        return found

    def add_struct(self, name, includes):
        if name in self.structs:
            includes.extend(self.structs[name][1])
            return
        before = dict(self.structs)
        fields, needs = [], []
        self.structs[name] = (fields, needs)
        try:
            for member, hint in self.members(name).items():
                used = set()
                c_type = self.c_type(hint, used, needs)
                fields.append((c_type, member, next(iter(used), None)))
            if not fields:
                raise UnsupportedType("no fields with hints")
        except UnsupportedType as e:
            self.structs = before  # nor the classes that have this one in them
            raise UnsupportedType(f"class '{name}': {e}") from None
        includes.extend(needs)

    def defined_as(self, fn):
        """The hints of ``fn`` as a named type that one of their modules defines and
        the program has a typedef for: [(c_type, header), ...], and the first of the
        modules whose source is not there."""
        hints = [a.annotation for a in fn.args.posonlyargs + fn.args.args] + [fn.returns]
        same = pyhints.Comparison(self.sources, self.program.header)
        found, missing, seen = [], None, set()
        for node in (n for hint in hints for n in pyhints.names_in(self.module, hint)):
            for module in (o.rpartition(".")[0] for o in self.module.origins(node)):
                path = self.program.header(module)
                if not path or module in seen or module in pyhints.OWN:
                    continue
                seen.add(module)
                source = self.sources(module)
                if source is None:
                    missing = missing or module
                    continue
                found += [(name, path) for name in same.callables(self.module, fn, source)
                          if self.program.kind(path, name) == "function"]
        return found, missing

    def function(self, name, fn):
        a = fn.args
        if a.vararg or a.kwarg or a.kwonlyargs:
            raise UnsupportedType("takes *args, **kwargs or parameters by name")
        for arg in a.posonlyargs + a.args:
            if arg.annotation is None:
                raise UnsupportedType(f"parameter '{arg.arg}' has no hint")
        if fn.returns is None:
            raise UnsupportedType("no hint for its result")
        try:
            self.functions.append((name, *self.signature(fn)))
        except UnsupportedType as why:
            found, missing = self.defined_as(fn)
            if len(found) > 1:
                raise UnsupportedType("has the hints of both " + " and ".join(
                    f"'{c_type}'" for c_type, _ in found[:2])) from None
            if missing and not found:
                raise UnsupportedType(f"{why}, and there is no source of '{missing}' "
                                      f"on Python's path") from None
            if not found:
                raise
            self.variables.append((name, found[0][0], [found[0][1]]))

    def signature(self, fn):
        """The C result and parameters of ``fn``, and the classes and headers in them."""
        a = fn.args
        classes, includes, params = set(), [], []
        for arg in a.posonlyargs + a.args:
            try:
                params.append((self.c_type(arg.annotation, classes, includes), ""))
            except UnsupportedType as e:
                raise UnsupportedType(f"parameter '{arg.arg}': {e}") from None
        if isinstance(fn, ast.AsyncFunctionDef):
            raise UnsupportedType("the result of an 'async def' has no C type")
        returns = pyhints.unquoted(fn.returns)
        if _name_of(returns) == "None":
            result = "void"
        elif _name_of(returns) == "str" and "str" not in self.module.names:
            raise UnsupportedType("the result: 'str' has no C type")
        else:
            try:
                result = self.c_type(returns, classes, includes)
            except UnsupportedType as e:
                raise UnsupportedType(f"the result: {e}") from None
        return result, params, classes, includes

    def read(self):
        for name, bindings in self.module.names.items():
            kinds = {b.kind for b in bindings}
            hint = bindings[0].node
            try:
                if not kinds & {"def", "variable"}:
                    if kinds == {"value"}:
                        self.data.append((name, "no hint"))
                elif len({b.typed_as() for b in bindings}) > 1:
                    raise UnsupportedType("is defined in several ways")
                elif kinds == {"def"}:
                    self.function(name, hint)
                else:
                    self.variable(name, hint)
            except (UnsupportedType, SyntaxError) as e:
                is_data = kinds == {"variable"} and not self.named(hint)
                (self.data if is_data else self.skipped).append((name, e))

    def variable(self, name, hint):
        hint = pyhints.unquoted(hint)
        typedef = self.typedef(hint)
        if typedef is None:
            raise UnsupportedType(f"'{ast.unparse(hint)}' has no C type")
        self.variables.append((name, typedef[0], [typedef[2]]))

    def render(self, functions, variables):
        includes = []
        for one in [*functions, *variables]:
            includes += one[-1]
        structs = [(name, [m[:2] for m in self.structs[name][0]])
                   for name in self.classes(functions)
                   if not self.program.defines(includes, name)]
        return linktypes.render_header(
            "linkpytypes", os.path.basename(self.module.path),
            [f[:3] for f in functions], structs, dict.fromkeys(includes),
            [v[:2] for v in variables])

    def classes(self, functions):
        """The classes in these, with those of their members, first."""
        fields = {name: s[0] for name, s in self.structs.items()}
        used = set().union(*(f[3] for f in functions))
        return linktypes.order_structs(used, fields)

    def other_struct(self, functions):
        """The first class in these that the program has as a struct of other members,
        in any of the headers that this one may include."""
        includes = [i for one in [*self.functions, *self.variables] for i in one[-1]]
        for name in self.classes(functions):
            members = [m[:2] for m in self.structs[name][0]]
            if self.program.defines(includes, name) and \
                    not self.program.has_members(includes, name, members):
                return name
        return None

    def refused(self, functions, variables):
        """Whether C refuses these, or linkpytypes cannot read a name in them."""
        names = [one[0] for one in [*functions, *variables]]
        for name in self.classes(functions):
            names += [name, *(field for _, field, _ in self.structs[name][0])]
        return not "".join(names).isascii() or \
            self.other_struct(functions) or \
            self.program.compiles(self.render(functions, variables))

    def why_refused(self, functions, variables):
        """Why C refuses the last of these."""
        other = self.other_struct([] if variables else functions[-1:])
        if other:
            return f"class '{other}' has other members than the program's struct"
        *others, last = variables or functions
        renamed = [*others, ("linkpy_probe", *last[1:])]
        if last[0].isascii() and not self.refused(
                functions if variables else renamed, renamed if variables else []):
            return "C has another meaning for this name"
        return "cannot be declared in C"

    def text(self):
        """The header, without what C refuses, such as names that it has words for."""
        self.read()
        functions, variables = self.functions, self.variables
        if self.refused(functions, variables):
            functions, variables = [], []
            for one in self.functions:
                if self.refused([*functions, one], []):
                    self.skipped.append((one[0], self.why_refused([*functions, one], [])))
                else:
                    functions.append(one)
            for one in self.variables:
                if self.refused(functions, [*variables, one]):
                    self.skipped.append((one[0], self.why_refused(functions, [*variables, one])))
                else:
                    variables.append(one)
        if not functions and not variables:
            self.skipped += self.data
        return self.render(functions, variables)


def module_header(path, dirs, out):
    """The header of the module ``path`` at ``out``; 1 if it cannot be read."""
    file = os.path.basename(path)
    try:
        module = pyhints.Module(path, file[:-len(".py")])
    except SyntaxError as e:
        line = f":{e.lineno}" if e.lineno else ""
        print(f"linkpytypes: {path}{line}: {e.msg}", file=sys.stderr)
        return 1
    except (OSError, ValueError) as e:
        print(f"linkpytypes: cannot read {path}: {e}", file=sys.stderr)
        return 1
    header = ModuleHeader(module, Program(dirs))
    text = header.text()
    for name, why in header.skipped:
        print(f"linkpytypes: {file}: {name}: {why}", file=sys.stderr)
    with open(out, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(text)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--src",
                      help="directory of Python sources (<mod>.py)")
    what.add_argument("--module", help="one module, for linkpytypes")
    ap.add_argument("-I", dest="dirs", action="append", default=[],
                    help="with --module: a directory of the program's headers")
    ap.add_argument("--hand", default=None,
                    help="optional directory of hand-written headers; when a "
                         "<mod>.py.h exists there it is copied verbatim instead "
                         "of being generated (hand-written wins)")
    ap.add_argument("--out", required=True,
                    help="output directory for the resulting headers; with "
                         "--module, the header")
    args = ap.parse_args(argv)
    if args.module:
        return module_header(args.module, args.dirs, args.out)

    os.makedirs(args.out, exist_ok=True)

    py_files = sorted(f for f in os.listdir(args.src) if f.endswith(".py"))
    for py in py_files:
        module = py[:-3]  # strip ".py"
        header = f"{module}.py.h"
        out_path = os.path.join(args.out, header)

        hand_path = os.path.join(args.hand, header) if args.hand else None
        if hand_path and os.path.exists(hand_path):
            shutil.copyfile(hand_path, out_path)
            continue

        try:
            text = generate_header(os.path.join(args.src, py))
        except (UnsupportedType, SyntaxError) as e:
            print(f"pyhgen: cannot generate {header}: {e}", file=sys.stderr)
            return 1
        with open(out_path, "w") as f:
            f.write(text)

    return 0


if __name__ == "__main__":
    sys.exit(main())
