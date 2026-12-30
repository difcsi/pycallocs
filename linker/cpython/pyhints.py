"""The type hints of a Python module, read from its source; nothing is run."""

import ast
import builtins
import collections.abc
import os


def unquoted(node):
    """The hint itself where it is written in quotes."""
    while isinstance(node, ast.Constant) and isinstance(node.value, str):
        node = ast.parse(node.value.strip(), mode="eval").body
    return node


def _dotted(node):
    """``a.b.c`` as a list of names, or [] for anything else."""
    names = []
    while isinstance(node, ast.Attribute):
        names.insert(0, node.attr)
        node = node.value
    return [node.id, *names] if isinstance(node, ast.Name) else []


class Module:
    """What the top level of a module defines, also in ``if`` and ``try`` there."""

    def __init__(self, path, name):
        self.path = path
        self.name = name
        self.functions = {}  # name -> its last def
        self.variables = {}  # name -> hint
        self.assigned = {}   # name -> value
        self.classes = {}    # name -> class
        self.imports = {}    # name -> what it may stand for, "package.module.name"
        with open(path, "rb") as f:
            self._read(ast.parse(f.read(), filename=path).body)

    def _read(self, statements):
        for s in statements:
            if isinstance(s, (ast.FunctionDef, ast.AsyncFunctionDef)):
                self.functions[s.name] = s
            elif isinstance(s, ast.ClassDef):
                self.classes[s.name] = s
            elif isinstance(s, ast.AnnAssign) and isinstance(s.target, ast.Name):
                self.variables[s.target.id] = s.annotation
                if s.value is not None:
                    self.assigned[s.target.id] = s.value
            elif isinstance(s, ast.Assign):
                for target in s.targets:
                    if isinstance(target, ast.Name):
                        self.assigned[target.id] = s.value
            elif type(s).__name__ == "TypeAlias":  # Python 3.12
                self.assigned[s.name.id] = s.value
            elif isinstance(s, ast.Import):
                for a in s.names:
                    self._import(a.asname or a.name.split(".")[0],
                                 a.name if a.asname else a.name.split(".")[0])
            elif isinstance(s, ast.ImportFrom) and s.module and not s.level:
                for a in s.names:
                    self._import(a.asname or a.name, f"{s.module}.{a.name}")
            elif isinstance(s, ast.If):
                self._read(s.body + s.orelse)
            elif isinstance(s, (ast.Try, getattr(ast, "TryStar", ast.Try))):
                self._read(s.body)
                for handler in s.handlers:
                    self._read(handler.body)
                self._read(s.orelse + s.finalbody)

    def _import(self, name, what):
        known = self.imports.setdefault(name, [])
        if what not in known:
            known.append(what)

    def origins(self, node):
        """What a hint that is a name from another module may stand for."""
        names = _dotted(node)
        if not names or names[0] in self.classes:
            return []
        return [".".join([what, *names[1:]])
                for what in self.imports.get(names[0], [])]


class Sources:
    """The modules on Python's path, by name, as ``Module``; None if there is no source."""

    def __init__(self, dirs):
        self.dirs = dirs
        self._modules = {}

    def __call__(self, name):
        if name not in self._modules:
            self._modules[name] = None
            for d in self.dirs:
                base = os.path.join(d, *name.split("."))
                for path in (os.path.join(base, "__init__.py"), f"{base}.py", f"{base}.pyi"):
                    if self._modules[name] is None and os.path.isfile(path):
                        try:
                            self._modules[name] = Module(path, name)
                        except (OSError, SyntaxError, ValueError):
                            pass
        return self._modules[name]


class Unknown(Exception):
    """Not a hint that can be compared."""


_BUILTIN = {"Dict": "dict", "List": "list", "Set": "set", "FrozenSet": "frozenset",
            "Tuple": "tuple", "Type": "type"}


class Comparison:
    """Whether hints of several modules are the same type.

    Each is spelled out: aliases replaced by what they stand for, names by where they
    are defined, those of ``typing`` by the newer ones, and unions sorted.
    ``preferred(module)`` picks among several modules a name may be imported from.
    """

    def __init__(self, sources, preferred):
        self.sources = sources
        self.preferred = preferred

    def spelled(self, module, node, within=()):
        node = unquoted(node)
        if isinstance(node, ast.Constant):
            if node.value is None or node.value is Ellipsis:
                return repr(node.value)
        elif isinstance(node, ast.List):
            return self._list(module, node.elts, within)
        elif isinstance(node, ast.BinOp) and isinstance(node.op, ast.BitOr):
            return self._union(module, [node.left, node.right], within)
        elif isinstance(node, (ast.Name, ast.Attribute)):
            return self._name(module, node, within)
        elif isinstance(node, ast.Subscript):
            base = self.spelled(module, node.value, within)
            args = node.slice.elts if isinstance(node.slice, ast.Tuple) else [node.slice]
            if base == "typing.Annotated":
                return self.spelled(module, args[0], within)
            if base == "typing.Optional":
                return self._union(module, [*args, ast.Constant(None)], within)
            if base == "typing.Union":
                return self._union(module, args, within)
            if base == "typing.Literal":
                return base + str([ast.dump(a) for a in args])
            return base + self._list(module, args, within)
        raise Unknown(ast.unparse(node))

    def _list(self, module, nodes, within):
        return "[" + ", ".join(self.spelled(module, n, within) for n in nodes) + "]"

    def _union(self, module, nodes, within):
        parts = set()
        for node in nodes:
            part = self.spelled(module, node, within)
            parts.update(part[1:-1].split(" | ") if part.startswith("(") else [part])
        return "(" + " | ".join(sorted(parts)) + ")" if len(parts) > 1 else parts.pop()

    def _name(self, module, node, within):
        origins = module.origins(node)
        if origins:
            found = [o for o in origins if self.preferred(o.rpartition(".")[0])] \
                or [o for o in origins if self.sources(o.rpartition(".")[0])] or origins
            return self._defined(found[0], within)
        if not isinstance(node, ast.Name):
            raise Unknown(ast.unparse(node))
        if node.id in module.classes or node.id in module.assigned:
            return self._defined(f"{module.name}.{node.id}", within, module)
        if hasattr(builtins, node.id):
            return node.id
        raise Unknown(node.id)

    def _defined(self, qualified, within, module=None):
        """The name that a module defines, or what it is an alias of."""
        where, _, name = qualified.rpartition(".")
        if where in ("typing", "typing_extensions"):
            if name in collections.abc.__all__:
                return f"collections.abc.{name}"
            return _BUILTIN.get(name, f"typing.{name}")
        if where == "collections.abc" or qualified in within:
            return qualified
        module = module or self.sources(where)
        if module is None or name in module.classes:
            return qualified
        within = (*within, qualified)
        if name in module.imports:
            return self._name(module, ast.Name(name), within)
        value = module.assigned.get(name)
        if isinstance(value, (ast.Name, ast.Attribute, ast.Subscript, ast.BinOp)) or \
                isinstance(value, ast.Constant) and isinstance(value.value, str):
            return self.spelled(module, value, within)
        return qualified

    def callables(self, module, fn, defining):
        """The aliases ``name = Callable[[...], ...]`` of the module ``defining`` that
        have the parameters and the result of the function ``fn`` of ``module``."""
        try:
            params = [self.spelled(module, a.annotation)
                      for a in fn.args.posonlyargs + fn.args.args]
            result = self.spelled(module, fn.returns)
        except (Unknown, SyntaxError):
            return []
        results = [result]
        if isinstance(fn, ast.AsyncFunctionDef):
            results = [f"collections.abc.Awaitable[{result}]",
                       f"collections.abc.Coroutine[typing.Any, typing.Any, {result}]"]
        names = []
        for name, value in defining.assigned.items():
            try:
                value = unquoted(value)
                if isinstance(value, ast.Subscript) and isinstance(value.slice, ast.Tuple) \
                        and len(value.slice.elts) == 2 \
                        and isinstance(value.slice.elts[0], ast.List) \
                        and self.spelled(defining, value.value) == "collections.abc.Callable" \
                        and [self.spelled(defining, p) for p in value.slice.elts[0].elts] == params \
                        and self.spelled(defining, value.slice.elts[1]) in results:
                    names.append(name)
            except (Unknown, SyntaxError):
                pass
        return names


def names_in(node):
    """The names that a hint is made of, ``a`` and ``a.b``."""
    node = unquoted(node)
    if _dotted(node):
        yield node
    else:
        for child in ast.iter_child_nodes(node):
            if isinstance(child, ast.expr):
                yield from names_in(child)
