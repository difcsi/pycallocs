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


class Binding:
    """What a statement gives a name: ``kind`` is "def", "class", "import",
    "variable" (with a hint) or "value" (without one)."""

    def __init__(self, kind, node=None, value=None, origin=None):
        self.kind = kind
        self.node = node      # the def or class, or the variable's hint
        self.value = value    # what is assigned, if that is known
        self.origin = origin  # of an import, "package.module.name"

    def typed_as(self):
        """The same for two bindings with the same hints."""
        n = self.node
        if self.kind == "def":
            hints = [a.annotation for a in n.args.posonlyargs + n.args.args] + [n.returns]
            return (type(n), is_generator(n), len(n.args.kwonlyargs), n.args.vararg is None,
                    n.args.kwarg is None, *(h and ast.dump(h) for h in hints))
        return self.kind, n and ast.dump(n), self.origin

    def key(self):
        return self.typed_as(), self.value and ast.dump(self.value)


def is_generator(fn):
    """Whether a ``yield`` is the function's own."""
    todo = list(fn.body)
    while todo:
        node = todo.pop()
        if isinstance(node, (ast.Yield, ast.YieldFrom)):
            return True
        if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef, ast.Lambda)):
            todo.extend(ast.iter_child_nodes(node))
    return False


def _flag(test):
    """True for a condition that holds in a module that is imported and read for its
    types, False for its opposite, None for any other."""
    if isinstance(test, ast.UnaryOp) and isinstance(test.op, ast.Not):
        flag = _flag(test.operand)
        return None if flag is None else not flag
    if _dotted(test)[-1:] == ["TYPE_CHECKING"]:
        return True
    if isinstance(test, ast.Compare) and _dotted(test.left) == ["__name__"] \
            and isinstance(test.ops[0], ast.Eq):
        return False
    return None


class Module:
    """What the names of a module are bound to at its end. A name has several bindings
    if that depends on a condition or on an exception."""

    def __init__(self, path, name):
        self.path = path
        self.name = name
        self.names = {}  # name -> [Binding, ...]
        with open(path, "rb") as f:
            self._read(ast.parse(f.read(), filename=path).body, self.names)

    def _read(self, statements, names):
        for s in statements:
            if isinstance(s, (ast.FunctionDef, ast.AsyncFunctionDef)):
                names[s.name] = [Binding("def", s)]
            elif isinstance(s, ast.ClassDef):
                names[s.name] = [Binding("class", s)]
            elif isinstance(s, ast.AnnAssign) and isinstance(s.target, ast.Name):
                names[s.target.id] = [Binding("variable", s.annotation, s.value)]
            elif isinstance(s, ast.Assign):
                for target in s.targets:
                    if isinstance(target, ast.Name):
                        self._assign(names, target.id, s.value)
            elif type(s).__name__ == "TypeAlias":  # Python 3.12
                names[s.name.id] = [Binding("value", None, s.value)]
            elif isinstance(s, ast.Import):
                for a in s.names:
                    name = a.asname or a.name.split(".")[0]
                    names[name] = [Binding("import", origin=a.name if a.asname else name)]
            elif isinstance(s, ast.ImportFrom) and s.module and not s.level:
                for a in s.names:
                    names[a.asname or a.name] = [
                        Binding("import", origin=f"{s.module}.{a.name}")]
            elif isinstance(s, ast.Delete):
                for target in s.targets:
                    if isinstance(target, ast.Name):
                        names.pop(target.id, None)
            elif isinstance(s, (ast.With, ast.AsyncWith)):
                self._read(s.body, names)
            elif isinstance(s, ast.If):
                flag = _flag(s.test)
                self._branches([s.body] * (flag is not False) + [s.orelse] * (not flag), names)
            elif isinstance(s, (ast.Try, getattr(ast, "TryStar", ast.Try))):
                self._branches([s.body + s.orelse, *(h.body for h in s.handlers)], names)
                self._read(s.finalbody, names)
            elif isinstance(s, (ast.For, ast.While)):
                self._branches([s.body + s.orelse, s.orelse], names)
            elif type(s).__name__ == "Match":  # Python 3.10
                self._branches([*(c.body for c in s.cases), []], names)

    def _assign(self, names, name, value):
        """A value without a hint: a name keeps the type that it was declared with, as
        a function does that is wrapped in this way and not with a decorator."""
        names[name] = [b if b.kind == "def" else
                       Binding("variable", b.node, value) if b.kind == "variable" else
                       Binding("value", None, value)
                       for b in names.get(name, [Binding("value")])]

    def _branches(self, bodies, names):
        after = []
        for body in bodies:
            after.append(dict(names))
            self._read(body, after[-1])
        names.clear()
        for name in dict.fromkeys(n for a in after for n in a):
            found = {b.key(): b for a in after for b in a.get(name, [])}
            names[name] = list(found.values())

    def class_(self, name):
        """The class of that name, if it is always that one."""
        found = self.names.get(name, [])
        return found[0].node if len(found) == 1 and found[0].kind == "class" else None

    def alias(self, name):
        """What the name stands for, if that is always the same."""
        found = self.names.get(name, [])
        return found[0].value if len(found) == 1 else None

    def origins(self, node):
        """What a hint that is a name from another module may stand for. An import
        counts before what replaces it if it fails."""
        names = _dotted(node)
        return [".".join([b.origin, *names[1:]])
                for b in self.names.get(names[0] if names else None, [])
                if b.kind == "import"]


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


# The names of typing that are not those of collections.abc or its own.
_TYPING = {"Dict": "dict", "List": "list", "Set": "set", "FrozenSet": "frozenset",
           "Tuple": "tuple", "Type": "type", "Text": "str",
           "AbstractSet": "collections.abc.Set",
           "ContextManager": "contextlib.AbstractContextManager",
           "AsyncContextManager": "contextlib.AbstractAsyncContextManager",
           "Deque": "collections.deque", "DefaultDict": "collections.defaultdict",
           "OrderedDict": "collections.OrderedDict", "Counter": "collections.Counter",
           "ChainMap": "collections.ChainMap"}
# What they define is their own, not an alias.
OWN = ("typing", "typing_extensions", "collections.abc", "builtins")


def _qualified(name):
    """The one name of what typing and other modules have under several."""
    where, _, name_there = name.rpartition(".")
    if where in ("typing", "typing_extensions"):
        if name_there in _TYPING:
            return _TYPING[name_there]
        if name_there in collections.abc.__all__:
            return f"collections.abc.{name_there}"
        return f"typing.{name_there}"
    return name_there if where == "builtins" else name


class Comparison:
    """Whether hints of several modules are the same type.

    Each is resolved to a value to be compared: aliases replaced by what they stand for,
    names by where they are defined, and unions as sets.
    ``preferred(module)`` picks among several modules a name may be imported from.
    """

    def __init__(self, sources, preferred):
        self.sources = sources
        self.preferred = preferred

    def resolved(self, module, node, within=()):
        """A name, (what, argument, ...) or a frozenset."""
        node = unquoted(node)
        if isinstance(node, ast.Constant):
            if node.value is None or node.value is Ellipsis:
                return repr(node.value)
        elif isinstance(node, ast.List):
            return "[]", *(self.resolved(module, n, within) for n in node.elts)
        elif isinstance(node, ast.BinOp) and isinstance(node.op, ast.BitOr):
            return self._union(module, [node.left, node.right], within)
        elif isinstance(node, (ast.Name, ast.Attribute)):
            return self._name(module, node, within)
        elif isinstance(node, ast.Subscript):
            base = self.resolved(module, node.value, within)
            args = node.slice.elts if isinstance(node.slice, ast.Tuple) else [node.slice]
            if base == "typing.Annotated":
                return self.resolved(module, args[0], within)
            if base == "typing.Optional":
                return self._union(module, [*args, ast.Constant(None)], within)
            if base == "typing.Union":
                return self._union(module, args, within)
            if base == "typing.Literal":
                return base, *(ast.dump(a) for a in args)
            return base, *(self.resolved(module, a, within) for a in args)
        raise Unknown(ast.unparse(node))

    def _union(self, module, nodes, within):
        parts = set()
        for node in nodes:
            part = self.resolved(module, node, within)
            parts.update(part if isinstance(part, frozenset) else [part])
        return frozenset(parts) if len(parts) > 1 else parts.pop()

    def _name(self, module, node, within):
        origins = module.origins(node)
        if origins:
            found = [o for o in origins if self.preferred(o.rpartition(".")[0])] \
                or [o for o in origins if self.sources(o.rpartition(".")[0])] or origins
            return self._defined(found[0], within)
        if not isinstance(node, ast.Name):
            raise Unknown(ast.unparse(node))
        if node.id in module.names:
            return self._defined(f"{module.name}.{node.id}", within, module)
        if hasattr(builtins, node.id):
            return node.id
        raise Unknown(node.id)

    def _defined(self, qualified, within, module=None):
        """The name that a module defines, or what it is an alias of."""
        where, _, name = qualified.rpartition(".")
        if where in OWN or qualified in within:
            return _qualified(qualified)
        module = module or self.sources(where)
        if module is None:
            return qualified
        within = (*within, qualified)
        if module.origins(ast.Name(name)):
            return self._name(module, ast.Name(name), within)
        value = module.alias(name)
        if isinstance(value, (ast.Name, ast.Attribute, ast.Subscript, ast.BinOp)) or \
                isinstance(value, ast.Constant) and isinstance(value.value, str):
            return self.resolved(module, value, within)
        return qualified

    def callables(self, module, fn, defining):
        """The aliases ``name = Callable[[...], ...]`` of the module ``defining`` that
        have the parameters and the result of the function ``fn`` of ``module``."""
        try:
            params = [self.resolved(module, a.annotation)
                      for a in fn.args.posonlyargs + fn.args.args]
            result = self.resolved(module, fn.returns)
        except (Unknown, SyntaxError):
            return []
        results = [result]
        if isinstance(fn, ast.AsyncFunctionDef) and not is_generator(fn):
            results = [("collections.abc.Awaitable", result),
                       ("collections.abc.Coroutine", "typing.Any", "typing.Any", result)]
        names = []
        for name in defining.names:
            try:
                value = defining.alias(name)
                value = value and unquoted(value)
                if isinstance(value, ast.Subscript) and isinstance(value.slice, ast.Tuple) \
                        and len(value.slice.elts) == 2 \
                        and isinstance(value.slice.elts[0], ast.List) \
                        and self.resolved(defining, value.value) == "collections.abc.Callable" \
                        and [self.resolved(defining, p) for p in value.slice.elts[0].elts] == params \
                        and self.resolved(defining, value.slice.elts[1]) in results:
                    names.append(name)
            except (Unknown, SyntaxError):
                pass
        return names


def names_in(module, node):
    """The names that a hint of the module is made of, ``a`` and ``a.b``."""
    try:
        node = unquoted(node)
    except SyntaxError:
        return
    if _dotted(node):
        yield node
        return
    parts = [n for n in ast.iter_child_nodes(node) if isinstance(n, ast.expr)]
    if isinstance(node, ast.Subscript):
        base = {_qualified(o) for o in module.origins(node.value)}
        if "typing.Literal" in base:
            return
        if "typing.Annotated" in base and isinstance(node.slice, ast.Tuple):
            parts = node.slice.elts[:1]
    for part in parts:
        yield from names_in(module, part)
