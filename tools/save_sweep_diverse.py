"""Build small, seeded covering arrays from validated save domains.

Nearest existing: tools/save_sweep_schema.py - checks supplied cases but cannot select pairwise witnesses.

Example schema fragment (a block enables generation unless "enabled" is false):
  "diverse_plan": {
    "primary": {"field": "track", "values": [1, 2, 3]},
    "dimensions": {"car": [1, 2], "weather": ["rain", "sun"],
                   "mode": [{"label": "race"}, {"label": "trial", "set": {"timer": true}}]},
    "constraints": [{"exclude": {"car": 2, "weather": "rain"}},
                    {"when": {"mode": "trial"}, "require": {"car": 1}}],
    "seed": 7, "max_cases": 12
  }
For coupled scenes use "primary": {"table": "scenes"}. The matching when_mutated
columns form one primary value. Rows may supply base and companion set fields.
A secondary {"from_primary": true} projects a column for pairwise coverage.
Without a block, --generate-diverse takes scene_fields or the first coupled table
and discovers other fields with finite domain, values or table declarations.
Explicit dimensions replace discovery. Numeric limits alone never create a domain.
Each pair must extend to a complete legal mutation. Greedy selection and reverse
deletion reduce the array but do not prove global minimality.
"""
import heapq
import itertools
import json
import random
import re
import struct
from collections import Counter

from save_sweep_schema import require


def domain(grammar, name, spec):
    """A scalar field list or named profiles that write several fields atomically."""
    if isinstance(spec, dict) and "table" in spec:
        spec = grammar.tables[spec["table"]]
        if isinstance(spec, dict):
            kind = grammar.fields[name]["type"]
            spec = [int(k) if kind == "int" or kind.startswith(("u", "s8", "s16", "s32")) else k
                    for k in spec]
    require(isinstance(spec, list) and spec, f"{name} requires a nonempty domain")
    options = []
    for value in spec:
        if isinstance(value, dict) and "label" in value:
            require(value.keys() <= {"label", "base", "set", "append_input"}, f"unknown profile key in {name}")
            option = dict(value)
        else:
            option = {"label": value, "set": {name: value}}
        require(option["label"] is not None and isinstance(option.get("set", {}), dict)
                and option.get("set", {}).keys() <= grammar.fields.keys(),
                f"invalid field or label in {name}")
        options.append(option)
    require(len({json.dumps(o["label"], sort_keys=True) for o in options}) == len(options),
            f"duplicate values in {name}")
    return options


def primary_domain(grammar, plan):
    spec = plan.get("primary")
    rules = [r for r in grammar.format.get("coupled_rules", []) if "require_pair_in" in r]
    if spec is None:
        fields = grammar.format.get("scene_fields", [])
        rule = next((r for r in rules if set(fields) <= set(r["when_mutated"])), None)
        require(rule or len(fields) == 1, "declare diverse_plan.primary as a field or coupled table")
        spec = {"table": rule["require_pair_in"]} if rule else fields[0]
    if isinstance(spec, str):
        spec = {"field": spec}
    require(isinstance(spec, dict) and ("field" in spec) != ("table" in spec),
            "primary needs one field or coupled table")
    if "field" in spec:
        name = spec["field"]
        field = grammar.fields[name]
        values = spec.get("values", spec.get("domain", field.get("values", field.get("domain", field))))
        return name, domain(grammar, name, values)
    table = spec["table"]
    options = list(grammar.primary_options(table, plan.get("dimensions", {})))
    return table, domain(grammar, table, options)


def discover(grammar, primary):
    """Keep derived fields out of automatic discovery. Other coupled tuples are atomic."""
    dimensions = {}
    taken = {primary}
    for rule in grammar.format.get("coupled_rules", []):
        taken.update(rule.get("auto_set", {}))
        if "require_pair_in" in rule:
            taken.update(rule["when_mutated"])
            table = rule["require_pair_in"]
            if table != primary:
                dimensions[table] = list(grammar.primary_options(table, {}))
    for key, field in grammar.fields.items():
        if key not in taken and field.keys() & {"values", "domain", "table"}:
            dimensions[key] = field.get("values", field.get("domain", field))
    return dimensions


def goals(indices):
    singles = [((axis, value),) for axis, value in enumerate(indices)]
    return set(singles) | {a + b for a, b in itertools.combinations(singles[1:], 2)}


def counts(items):
    return {"primary": sum(item[0][0] == 0 for item in items),
            "values": sum(len(item) == 1 and item[0][0] != 0 for item in items),
            "pairs": sum(len(item) == 2 for item in items)}


def coverage(cases, dimensions):
    items = set()
    for case in cases:
        items.update(goals([json.dumps(case["dimensions"][k], sort_keys=True) for k in dimensions]))
    return counts(items)


class Planner:
    def __init__(self, grammar, bases, plan, seed):
        self.grammar, self.bases = grammar, bases
        self.include_baseline = False
        self.random = random.Random(seed)
        self.raw = {k: grammar.encode(data) if grammar.is_json else grammar.baseline(data, raw)
                    for k, (data, raw) in bases.items()}
        require(isinstance(plan.get("dimensions", {}), dict), "dimensions must be an object")
        name, primary = primary_domain(grammar, plan)
        self.names, self.domains = [name], [primary]
        dimensions = plan["dimensions"] if "dimensions" in plan else discover(grammar, name)
        for name, spec in dimensions.items():
            require(name not in self.names, f"duplicate dimension {name}")
            if spec == {"from_primary": True}:
                spec = list(dict.fromkeys(o["set"][name] for o in primary))
            self.names.append(name)
            self.domains.append(domain(grammar, name, spec))
        self.order = []
        for options in self.domains:
            order = list(range(len(options)))
            self.random.shuffle(order)
            self.order.append(order)
            for option in options:
                require("base" not in option or option["base"] in bases, "unknown profile donor")
        self.rules = [*grammar.schema.get("constraints", []), *grammar.format.get("constraints", []),
                      *plan.get("constraints", [])]
        for rule in self.rules:
            require(isinstance(rule, dict) and rule.keys() <= {"when", "exclude", "require"}
                    and ("exclude" in rule or "require" in rule),
                    "constraints use optional when and require or exclude")
            for tests in rule.values():
                require(isinstance(tests, dict) and tests and tests.keys() <= set(self.names) | set(grammar.fields) | {"base"},
                        "unknown or empty constraint")
        # Resolve coupled, conditional and overlapping columns before free dimensions,
        # so an impossible tuple never enumerates unrelated equipment or time choices.
        self.constraint_keys = {k for rule in self.rules for tests in rule.values() for k in tests}
        involved = self.constraint_keys.copy()
        for rule in grammar.format.get("coupled_rules", []):
            involved.update(re.findall(r"\$field\.(\w+)", json.dumps(rule)))
            for key in ("when_mutated", "when_equals", "require_non_negative", "auto_set"):
                involved.update(rule.get(key, []))
            for key, triggers in rule.get("require_changed_if_differs", {}).items():
                involved.update([key, *triggers])
        columns = [{k for opt in options for k in opt.get("set", {})} for options in self.domains]
        repeated = Counter(k for keys in columns for k in keys)
        involved.update(k for k, n in repeated.items() if n > 1)
        self.bound = {i for i, keys in enumerate(columns) if i == 0 or keys & involved or self.names[i] in involved
                      or any("base" in o for o in self.domains[i])}
        self.seen = Counter()
        self.rows = []
        self.error = "no compatible assignments"

    def legal(self, state):
        def matches(tests):
            return all(k in state and state[k] == v for k, v in tests.items())

        for rule in self.rules:
            if matches(rule.get("when", {})):
                if "exclude" in rule and matches(rule["exclude"]):
                    return False
                if any(k in state and state[k] != v for k, v in rule.get("require", {}).items()):
                    return False
        return True

    def compatible_case(self, changes, labels, base, *, partial=False):
        for donor in ([base] if base else self.bases):
            case = {"set": changes, "base": donor, "dimensions": labels}
            try:
                data = self.grammar.changed(self.bases[donor][0], case)
                fields = {k: self.grammar.field(data, k) for k in self.constraint_keys & self.grammar.fields.keys()}
                if not self.legal({**fields, **labels, "base": donor}):
                    continue
                if not partial and not self.include_baseline and self.grammar.encode(data) == self.raw[donor]:
                    self.error = "byte-identical to donor"
                    continue
            except (ValueError, struct.error, OverflowError) as exc:
                self.error = str(exc)
                continue
            return case
        return None

    def witness(self, fixed):
        """Extend one missing tuple, pruning conflicts as soon as their fields are known."""
        bound = self.bound | fixed.keys()
        axes = sorted(fixed) + sorted(bound - fixed.keys()) + [i for i in range(len(self.names)) if i not in bound]

        def search(indices, changes, labels, base):
            if len(indices) == len(self.names):
                case = self.compatible_case(changes, labels, base)
                if not case:
                    return None
                ordered = [indices[i] for i in range(len(self.names))]
                script = ",".join(filter(None, (self.domains[a][i].get("append_input") for a, i in enumerate(ordered))))
                if script:
                    case["append_input"] = script
                return goals(ordered), case
            if len(indices) == len(bound) and not self.compatible_case(changes, labels, base, partial=True):
                return None
            axis = axes[len(indices)]

            def priority(i):
                single = ((axis, i),)
                pairs = [tuple(sorted(((j, v), (axis, i)))) for j, v in indices.items() if axis and j]
                return (sum(not self.seen[p] for p in pairs), not self.seen[single], -self.seen[single])

            choices = [fixed[axis]] if axis in fixed else sorted(self.order[axis], key=priority, reverse=True)
            for i in choices:
                opt = self.domains[axis][i]
                update = opt.get("set", {})
                if base and opt.get("base", base) != base:
                    continue
                if any(k in changes and changes[k] != v for k, v in update.items()):
                    continue
                values = {**labels, self.names[axis]: opt["label"]}
                source = opt.get("base", base)
                merged = {**changes, **update}
                state = {**merged, **values}
                if source:
                    state["base"] = source
                if not self.legal(state):
                    continue
                result = search({**indices, axis: i}, merged, values, source)
                if result:
                    return result
            return None
        return search({}, {}, {}, None)

    def cover(self):
        # Start with the largest pair grid if it dominates the primary lower bound.
        axes = sorted(range(1, len(self.names)), key=lambda i: -len(self.order[i]))
        if len(axes) >= 2:
            a, b = sorted(axes[:2])
            if len(self.order[a]) * len(self.order[b]) > len(self.order[0]):
                for i, j in itertools.product(self.order[a], self.order[b]):
                    self.add(((a, i), (b, j)))
        # Seed each remaining scene once, then repair missing secondary interactions.
        for axis, order in enumerate(self.order):
            for i in order:
                self.add(((axis, i),))
        for a, b in itertools.combinations(range(1, len(self.names)), 2):
            for i, j in itertools.product(self.order[a], self.order[b]):
                self.add(((a, i), (b, j)))
        # Remove redundant witnesses, then greedily rank the remaining set by marginal gain.
        keep = []
        for covered, case in reversed(self.rows):
            if all(self.seen[item] > 1 for item in covered):
                self.seen.subtract(covered)
            else:
                keep.append((covered, case))
        self.random.shuffle(keep)
        remaining = set(self.seen)
        ordered = []
        # Gains can only decrease. Recheck the heap leader instead of rescanning
        # thousands of primary rows for every slot.
        def rank(index):
            fresh = keep[index][0] & remaining
            return (not any(item[0][0] == 0 for item in fresh), -len(fresh), index)

        heap = [rank(i) for i in range(len(keep))]
        heapq.heapify(heap)
        while heap:
            *_, index = heapq.heappop(heap)
            current = rank(index)
            if heap and current > heap[0]:
                heapq.heappush(heap, current)
                continue
            covered, case = keep[index]
            remaining -= covered
            case.update(id=f"D{len(ordered) + 1:03d}", category="Diverse")
            ordered.append((covered, case))
        return ordered

    def add(self, target):
        if self.seen[target]:
            return
        result = self.witness(dict(target))
        if result:
            self.rows.append(result)
            self.seen.update(result[0])
        elif target[0][0] == 0:
            label = self.domains[0][target[0][1]]["label"]
            raise ValueError(f"no legal mutation for primary {label}: {self.error}")


def generate(grammar, bases, seed=None, max_cases=None, *, include_baseline=False):
    plan = grammar.schema.get("diverse_plan", {})
    seed = plan.get("seed", 0) if seed is None else seed
    max_cases = plan.get("max_cases") if max_cases is None else max_cases
    require(type(seed) is int, "seed must be an integer")
    require(max_cases is None or type(max_cases) is int and max_cases > 0, "max-cases must be positive")
    require(plan.keys() <= {"enabled", "primary", "dimensions", "constraints", "seed", "max_cases"},
            "unknown diverse_plan option")
    planner = Planner(grammar, bases, plan, seed)
    planner.include_baseline = include_baseline
    rows = planner.cover()
    chosen = rows[:max_cases]
    cases = [case for _, case in chosen]
    return cases, {"seed": seed, "max_cases": max_cases, "dimensions": planner.names,
                   "full_cases": len(rows), "legal": counts(planner.seen),
                   "covered": coverage(cases, planner.names)}


def scene_plan(grammar, bases, seed, max_cases):
    """Retain positive profiles alongside the generated scene witnesses in automatic sweeps."""
    if not grammar.schema.get("bootstrap", {}).get("auto_discovered"):
        return generate(grammar, bases, seed, max_cases)
    rows, plan = generate(grammar, bases, seed, max_cases, include_baseline=True)
    mutations, baselines = [], []
    for row in rows:
        data, raw = bases[row["base"]]
        if grammar.encode(grammar.changed(data, row)) == grammar.baseline(data, raw):
            baselines.append(row)
        else:
            mutations.append(row)
    # A scene already covered by the live baseline must not be replayed as a mutation.
    plan["baseline_scenes"] = baselines
    limit = max_cases if max_cases is not None else plan["max_cases"]
    return (mutations + grammar.schema.get("mutations", []))[:limit], plan
