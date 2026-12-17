#!/usr/bin/env python3
"""Tests for check_complexity.py. Run: python tools/test_check_complexity.py"""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_complexity as cc  # noqa: E402


def problems(source: str) -> list[str]:
    """Names of the declarations the checker complains about."""
    return [f.name for f in cc.check_text(source, "t.hpp")]


class CheckComplexityTest(unittest.TestCase):
    def test_documented_function_passes(self):
        self.assertEqual(problems("namespace ht {\n// Adds.\n// Time: O(1)\nint f(int a);\n}\n"), [])

    def test_missing_time_is_reported(self):
        self.assertEqual(problems("namespace ht {\n// Adds.\nint f(int a);\n}\n"), ["f"])

    def test_no_comment_is_reported(self):
        self.assertEqual(problems("namespace ht {\nint f(int a) { return a; }\n}\n"), ["f"])

    def test_time_without_big_o_is_reported(self):
        self.assertEqual(problems("namespace ht {\n// Time: fast\nint f(int a);\n}\n"), ["f"])

    def test_blank_line_separates_comment_from_declaration(self):
        self.assertEqual(problems("namespace ht {\n// Time: O(1)\n\nint f(int a);\n}\n"), ["f"])

    def test_detail_namespace_is_skipped(self):
        src = "namespace ht {\nnamespace detail {\nint f(int a);\nstruct S { int g(); };\n}\n}\n"
        self.assertEqual(problems(src), [])

    def test_anonymous_namespace_is_skipped(self):
        self.assertEqual(problems("namespace {\nint f(int a);\n}\n"), [])

    def test_class_needs_time_and_members_too(self):
        src = "namespace ht {\n// A thing.\nstruct S {\n    int g() const;\n};\n}\n"
        self.assertEqual(problems(src), ["S", "g"])

    def test_documented_class_and_members_pass(self):
        src = (
            "namespace ht {\n// A thing.\n// Time: O(1)  Space: O(1)\nstruct S {\n"
            "    // Time: O(n)\n    int g() const;\n};\n}\n"
        )
        self.assertEqual(problems(src), [])

    def test_private_section_is_skipped(self):
        src = (
            "namespace ht {\n// Time: O(1)\nclass C {\npublic:\n    // Time: O(1)\n    int a();\n"
            "private:\n    int b();\n};\n}\n"
        )
        self.assertEqual(problems(src), [])

    def test_class_defaults_to_private_and_struct_to_public(self):
        self.assertEqual(problems("namespace ht {\n// Time: O(1)\nclass C {\n    int a();\n};\n}\n"), [])
        self.assertEqual(problems("namespace ht {\n// Time: O(1)\nstruct C {\n    int a();\n};\n}\n"), ["a"])

    def test_defaulted_and_deleted_are_skipped(self):
        src = "namespace ht {\n// Time: O(1)\nstruct S {\n    S() = default;\n    S(const S&) = delete;\n};\n}\n"
        self.assertEqual(problems(src), [])

    def test_concepts_aliases_variables_enums_are_skipped(self):
        src = (
            "namespace ht {\ntemplate <class T> concept C = requires(T t) { t.f(); };\n"
            "template <class T> using A = T;\ninline constexpr int kX = f(3);\nenum class E { a, b };\n"
            "using std::move;\nstatic_assert(sizeof(int) == 4);\n}\n"
        )
        self.assertEqual(problems(src), [])

    def test_template_function_and_constructor_and_operator(self):
        src = (
            "namespace ht {\n// Time: O(1)\ntemplate <class T>\nconstexpr T id(T v) { return v; }\n"
            "// Time: O(1)\nstruct S {\n    explicit S(int);\n    // Time: O(1)\n    bool operator==(const S&) const;\n};\n}\n"
        )
        self.assertEqual(problems(src), ["S"])  # the constructor lacks a comment

    def test_template_specialization_is_a_class(self):
        src = "namespace ht {\ntemplate <>\nstruct Id<void> {\n};\n}\n"
        self.assertEqual(problems(src), ["Id"])

    def test_braces_in_strings_and_comments_are_ignored(self):
        src = (
            'namespace ht {\n// Time: O(1)\nint f() { const char* s = "}"; /* } */ return 0; }\n'
            "// Time: O(1)\nint g();\nint h();\n}\n"
        )
        self.assertEqual(problems(src), ["h"])

    def test_function_body_is_not_scanned_for_declarations(self):
        src = "namespace ht {\n// Time: O(1)\nint f() {\n    if (x) { y(); }\n    return g(1);\n}\n}\n"
        self.assertEqual(problems(src), [])

    def test_ignore_marker(self):
        self.assertEqual(problems("namespace ht {\n// complexity-lint: ignore\nint f();\n}\n"), [])

    def test_data_member_with_brace_initializer_is_not_a_function(self):
        src = "namespace ht {\n// Time: O(1)\nstruct S {\n    int key{};\n    // Time: O(1)\n    int f() const;\n};\n}\n"
        self.assertEqual(problems(src), [])

    def test_time_may_precede_space_on_one_line(self):
        self.assertEqual(problems("namespace ht {\n// Time: O(n)  Space: O(1)\nint f();\n}\n"), [])

    def test_space_alone_does_not_count_as_time(self):
        self.assertEqual(problems("namespace ht {\n// Space: O(1)\nint f();\n}\n"), ["f"])

    def test_preprocessor_lines_are_skipped(self):
        src = "#pragma once\n#include <vector>\n#define X(a) \\\n  a\nnamespace ht {\n// Time: O(1)\nint f();\n}\n"
        self.assertEqual(problems(src), [])


class RepositoryTest(unittest.TestCase):
    def test_repository_headers_are_documented(self):
        root = Path(__file__).resolve().parent.parent / "include" / "ht"
        found = []
        for file in sorted(root.rglob("*.hpp")):
            found.extend(str(f) for f in cc.check_text(file.read_text(encoding="utf-8"), file.as_posix()))
        self.assertEqual(found, [])


if __name__ == "__main__":
    unittest.main()
