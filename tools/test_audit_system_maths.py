#!/usr/bin/env python3
"""What audit_system_maths.py has to find, and what it has to leave alone."""
import sys

from audit_system_maths import findings

FOUND = ("f32 a = std::sin(x);", "a = std::atan2(\n y, x);", "a = sinf(x);", "a = ::cosf (x);", "a = -pow(x, 2);",
         "std::hypot(x, y, z)", "std::log10(x)", "std::acosf(x)", "__builtin_expf(x)", "rand() % 6", "std::srand(1);",
         "std::uniform_int_distribution<int> d(1, 6);", "std::shuffle(a, b, g);", "std::random_device{}()",
         "std::lerp(a, b, t)", 'f("a // b", std::cos(x))')
LEFT = ("maths::sin(x)", "osc::maths::log(x)", "spdlog::log(level, x)", "report.log(x)", "report->log(x)", "cr_sinf(x)",
        "// std::sin(x)", "/* rand() */", 'warn("std::sin(x)")', "std::sqrt(x)", "std::nearbyint(x)", "is_sin(x)",
        "std::remainder(x, y)", "random.range(0, 1)", "std::mt19937 engine_;")

wrong = [f"not found: {c}" for c in FOUND if not list(findings("a.cpp", c))]
wrong += [f"found: {c}" for c in LEFT if list(findings("a.cpp", c))]
print("\n".join(wrong) or f"PASS: {len(FOUND)} found, {len(LEFT)} left alone")
sys.exit(1 if wrong else 0)
