import sys

import app

_f = app.f


def refs():
    return sys.getrefcount(app) + sys.getrefcount(_f) + sys.getrefcount(app.items)


def replace_f(with_other):
    app.f = app.other if with_other else _f


def closed():
    return app.Body.closed
