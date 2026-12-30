"""The type hints of a Python module, read from its source; nothing is run."""

import ast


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
