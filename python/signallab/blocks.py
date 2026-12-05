"""Block declaration: @block and Param, in the same terms as the C++ block SDK."""

from __future__ import annotations

import types
from dataclasses import dataclass, field
from typing import Any

TASKS = ("anomaly", "classify", "regress", "transform")


@dataclass
class Param:
    """A setting of a block. Studio builds the settings panel from these, as for C++ blocks."""

    type: str
    default: Any
    label: str = ""
    min: float | None = None
    max: float | None = None
    unit: str = ""
    options: list[str] = field(default_factory=list)
    help: str = ""

    @staticmethod
    def number(default: float, min: float | None = None, max: float | None = None, label: str = "", unit: str = "", help: str = ""):
        return Param("number", float(default), label, min, max, unit, [], help)

    @staticmethod
    def integer(default: int, min: int | None = None, max: int | None = None, label: str = "", unit: str = "", help: str = ""):
        return Param("integer", int(default), label, min, max, unit, [], help)

    @staticmethod
    def boolean(default: bool, label: str = "", help: str = ""):
        return Param("bool", bool(default), label, None, None, "", [], help)

    @staticmethod
    def choice(options: list[str], default: str, label: str = "", help: str = ""):
        if default not in options:
            raise ValueError(f"default {default!r} is not one of {options}")
        return Param("enum", default, label, None, None, "", list(options), help)

    @staticmethod
    def text(default: str = "", label: str = "", help: str = ""):
        return Param("string", str(default), label, None, None, "", [], help)

    def spec(self, key: str) -> dict:
        """The same JSON as signallab::sdk::to_json(ParamSpec)."""
        j = {"key": key, "label": self.label or key, "type": self.type, "default": self.default,
             "unit": self.unit, "description": self.help, "required": False}
        if self.min is not None:
            j["min"] = self.min
        if self.max is not None:
            j["max"] = self.max
        if self.options:
            j["options"] = self.options
        return j

    def check(self, key: str, value: Any) -> Any:
        if self.type == "number":
            value = float(value)
        elif self.type == "integer":
            if float(value) != int(float(value)):
                raise ValueError(f"{key}: must be a whole number")
            value = int(float(value))
        elif self.type == "bool":
            value = bool(value)
        elif self.type == "enum":
            if value not in self.options:
                raise ValueError(f"{key}: must be one of {self.options}")
        else:
            value = str(value)
        if self.min is not None and value < self.min:
            raise ValueError(f"{key}: must be at least {self.min}")
        if self.max is not None and value > self.max:
            raise ValueError(f"{key}: must be at most {self.max}")
        return value


def block(id: str, title: str, task: str, description: str = "", category: str = "AI"):
    """Declares a class as a SignalLab block. `task`: anomaly, classify, regress or transform."""
    if task not in TASKS:
        raise ValueError(f"task must be one of {TASKS}")

    def wrap(cls):
        cls.__signallab__ = {"id": id, "title": title, "task": task, "description": description, "category": category}
        return cls

    return wrap


def params_of(cls) -> dict[str, Param]:
    out = {}
    for klass in reversed(cls.__mro__):
        for k, v in vars(klass).items():
            if isinstance(v, Param):
                out[k] = v
    return out


def load_block(code: str, name: str = "block.slblock.py"):
    """Runs a block file's code and returns its block class."""
    module = types.ModuleType(name.replace(".", "_"))
    module.__file__ = name
    exec(compile(code, name, "exec"), module.__dict__)
    found = [v for v in module.__dict__.values() if isinstance(v, type) and hasattr(v, "__signallab__")]
    if not found:
        raise ValueError(f"{name}: no class decorated with @block")
    if len(found) > 1:
        raise ValueError(f"{name}: more than one @block class")
    if not callable(getattr(found[0], "fit", None)):
        raise ValueError(f"{name}: the block class has no fit() method")
    return found[0]


def describe(cls) -> dict:
    meta = dict(cls.__signallab__)
    meta["params"] = [p.spec(k) for k, p in params_of(cls).items()]
    meta["doc"] = (cls.__doc__ or "").strip()
    return meta


def instantiate(cls, values: dict | None = None):
    """A block object with its settings: defaults, overridden by `values` (checked)."""
    obj = cls()
    values = values or {}
    for key, p in params_of(cls).items():
        setattr(obj, key, p.check(key, values[key]) if key in values else p.default)
    unknown = set(values) - set(params_of(cls))
    if unknown:
        raise ValueError(f"unknown setting(s): {', '.join(sorted(unknown))}")
    return obj
