from collections.abc import Callable
from typing import Any, Tuple

Request = Tuple[str, int]
Handler = Callable[[Request, int], bytes]
