"""A Python host registering a uniqtype-mode library it refuses, twice: the
second register raises the same refusal, not an empty registration."""
import _linkpy_uq

errors = []
for _ in range(2):
    try:
        names = _linkpy_uq.register("./libinit.so")
    except ImportError as e:
        errors.append(str(e))
    else:
        raise SystemExit(f"registered: {names}")
if errors[1] != errors[0]:
    raise SystemExit(f"refused differently: {errors}")
print("refused:", errors[0])
print("refused again")
