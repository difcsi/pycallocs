import sys


def refs():
    import app
    return sum(sys.getrefcount(o) for o in (app, app.first_add, app.instance, app.Class, app.shared, app.closing))


def replace_add(with_other):
    import app
    app.add = app.other_add if with_other else app.first_add


def is_add(object):
    import app
    return object is app.add


def closes():
    import app
    return app.Closing.closes


def is_number(object):
    import app
    return object is app.number
