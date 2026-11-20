"""Site-wide rules for component pages (docs/guides/adding-a-component.md § 7).

- Formulas are LaTeX: no `^(`, `Σ` or Unicode sub/superscripts outside code
  and math.
- Every component section (a heading whose next level has "IO pins") has a
  Behavior section with one "C++ example" and an Implementation section with
  "Structural implementation" and "Behavioral implementation".
- Every C++ example uses standard headers only. A page's examples compile,
  in page order, as one program with -Wall -Wextra -Werror, after the
  examples of any page named by `<!-- cpp-example-uses: PATH -->` (relative
  to the page): an example may build on the ones before it, as a reader
  meets them. Snippet includes (`--8<-- "FILE:SECTION"`) are expanded.
- A `<!-- cpp-example-rows: SCENARIO CALL -> OUTPUTS -->` comment after an
  example replays every binary row of SCENARIO's exported example table
  through it. CALL names the function with pin names as arguments, for
  example `float_add_ref(A, B, SUB, RM)`; OUTPUTS are fields of the result
  (`Y FLAGS`), or `=PIN` when the result is a single value.

Usage: DocumentationStyleTest.py [VisualizerSessionProbe] [compiler]
Without the probe, the row replays are skipped.
"""

import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

REPOSITORY = Path(__file__).resolve().parents[2]
PROBE = sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else None
COMPILER = sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else "c++"
PAGES = sorted((REPOSITORY / "site-docs").rglob("*.md"))
HEADING = re.compile(r"(?m)^(#{1,6}) (.+?)\s*$")
FENCE = re.compile(r"(?ms)^```.*?^```")
ROWS = re.compile(r"<!-- cpp-example-rows: ([a-z0-9-]+) ([A-Za-z0-9_<>:,]+)\(([^)]*)\) -> ([A-Za-z0-9_= ]+) -->")
BAD_MATH = re.compile(r"\^\(|Σ|[⁰¹²³⁴⁵⁶⁷⁸⁹⁻⁺₀₁₂₃₄₅₆₇₈₉ᵢⱼₖₙ]")
MARKER = re.compile(r"<!-- simulator-examples: ([a-z0-9-]+) ([A-Za-z0-9_]+) -->")


def prose(text):
    """The page without code, math, comments, HTML tags and link targets."""
    text = FENCE.sub("", text)
    text = re.sub(r"(?s)<!--.*?-->", "", text)
    text = re.sub(r"(?s)\$\$.*?\$\$", "", text)
    text = re.sub(r"\$[^$\n]+\$", "", text)
    text = re.sub(r"`[^`\n]*`", "", text)
    text = re.sub(r"<[^>\n]+>", "", text)
    return re.sub(r"\]\([^)]*\)", "]", text)


def headings(text):
    """(level, title, start, end of its section) for every heading outside code."""
    blanked = FENCE.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)
    found = [(len(m.group(1)), m.group(2), m.start()) for m in HEADING.finditer(blanked)]
    result = []
    for i, (level, title, start) in enumerate(found):
        end = next((s for l, _, s in found[i + 1:] if l <= level), len(text))
        result.append((level, title, start, end))
    return result


def component_sections(text):
    """(title, body, level) of every section whose children include IO pins."""
    all_headings = headings(text)
    sections = []
    for i, (level, title, start, end) in enumerate(all_headings):
        children = [t for l, t, s, e in all_headings if start < s < end and l == level + 1]
        if "IO pins" in children:
            sections.append((title, text[start:end], level))
    return sections


SNIPPET = re.compile(r'(?m)^--8<-- "([^":]+)(?::([A-Za-z0-9_-]+))?"\s*$')
USES = re.compile(r"<!-- cpp-example-uses: ([^ ]+) -->")


def expand(code):
    """Replace pymdownx snippet lines by the file section they name."""
    def section(match):
        text = (REPOSITORY / match.group(1)).read_text(encoding="utf-8")
        if not match.group(2):
            return text
        name = re.escape(match.group(2))
        found = re.search(rf"(?ms)^.*?--8<-- \[start:{name}\][^\n]*\n(.*?)^.*?--8<-- \[end:{name}\]", text)
        if not found:
            raise ValueError(f"no snippet section {match.group(2)} in {match.group(1)}")
        return found.group(1)
    return SNIPPET.sub(section, code)


def page_program(page, seen=None):
    """The page's C++ examples in order, after those of the pages it uses."""
    seen = set() if seen is None else seen
    if page in seen:
        return ""
    seen.add(page)
    text = page.read_text(encoding="utf-8")
    program = "".join(page_program((page.parent / used).resolve(), seen) for used in USES.findall(text))
    for _, blocks, _ in cpp_examples(text):
        program += "".join(expand(block) + "\n" for block in blocks)
    return program


def cpp_examples(text):
    """(page section title, code) of every C++ example."""
    examples = []
    for level, title, start, end in headings(text):
        if title == "C++ example":
            body = text[start:end]
            examples.append((title, re.findall(r"(?ms)^```cpp\n(.*?)^```", body), body))
    return examples


class DocumentationStyleTest(unittest.TestCase):
    def test_formulas_are_latex(self):
        problems = []
        for page in PAGES:
            for number, line in enumerate(prose(page.read_text(encoding="utf-8")).splitlines(), 1):
                if BAD_MATH.search(line):
                    problems.append(f"{page.relative_to(REPOSITORY)}: {line.strip()[:100]}")
        self.assertEqual(problems, [], "\n" + "\n".join(problems))

    def test_component_sections_follow_the_template(self):
        problems = []
        for page in PAGES:
            text = page.read_text(encoding="utf-8")
            for title, body, level in component_sections(text):
                sub = [(l - level, t) for l, t, _, _ in headings(body)]
                names = [t for _, t in sub]
                where = f"{page.relative_to(REPOSITORY)}: {title}"
                for required in ("Behavior", "Implementation"):
                    if (1, required) not in sub:
                        problems.append(f"{where}: no {required}")
                if (2, "C++ example") not in sub:
                    problems.append(f"{where}: no C++ example")
                elif names.count("C++ example") != 1:
                    problems.append(f"{where}: {names.count('C++ example')} C++ examples")
                for required in ("Structural implementation", "Behavioral implementation"):
                    if (2, required) not in sub:
                        problems.append(f"{where}: no {required}")
        self.assertEqual(problems, [], "\n" + "\n".join(problems))

    def test_cpp_examples_compile(self):
        problems = []
        with tempfile.TemporaryDirectory(prefix="circuitsim-doc-style-") as directory:
            for page in PAGES:
                text = page.read_text(encoding="utf-8")
                examples = cpp_examples(text)
                if not examples:
                    continue
                where = str(page.relative_to(REPOSITORY))
                if any(len(blocks) != 1 for _, blocks, _ in examples):
                    problems.append(f"{where}: a C++ example without exactly one code block")
                if any(re.search(r'#include\s*"', block) for _, blocks, _ in examples for block in blocks):
                    problems.append(f"{where}: a C++ example includes a project header")
                    continue
                source = Path(directory) / "example.cpp"
                source.write_text(page_program(page.resolve()))
                run = subprocess.run([COMPILER, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", str(source)],
                                     capture_output=True, text=True)
                if run.returncode:
                    first = next((l for l in run.stderr.splitlines() if "error" in l), run.stderr[:200])
                    problems.append(f"{where}: does not compile: {first.split('example.cpp:')[-1]}")
        self.assertEqual(problems, [], "\n" + "\n".join(problems))

    def test_cpp_examples_reproduce_example_rows(self):
        if not PROBE:
            self.skipTest("no VisualizerSessionProbe given")
        replayed = 0
        for page in PAGES:
            text = page.read_text(encoding="utf-8")
            tests = dict(MARKER.findall(text))
            for scenario, function, arguments, outputs in ROWS.findall(text):
                with self.subTest(page=page.name, scenario=scenario):
                    # The example whose code block precedes this comment.
                    code = page_program(page.resolve())
                    test = tests.get(scenario)
                    self.assertIsNotNone(test, f"{scenario} has no simulator-examples marker on {page.name}")
                    export = json.loads(subprocess.check_output([PROBE, "examples", test, scenario], text=True))
                    checks = []
                    for row in export["rows"]:
                        if any(set(bits) - {"0", "1"} for bits in row["inputs"].values()):
                            continue
                        values = {n: f"{int(b, 2)}ULL" for n, b in row["inputs"].items()}
                        call = re.sub(r"[A-Za-z_][A-Za-z0-9_]*", lambda m: values.get(m.group(0), m.group(0)), arguments)
                        checks.append(f"{{ const auto r = {function}({call}); (void)r;")
                        for name in outputs.split():
                            pin = name.lstrip("=")
                            bits = row["expectedOutputs"].get(pin)
                            if bits is None or set(bits) - {"0", "1"}:
                                continue
                            mask = (1 << len(bits)) - 1
                            got = "r" if name.startswith("=") else f"r.{pin}"
                            checks.append(f'check((uint64_t({got}) & {mask}ULL) == {int(bits, 2)}ULL, "{row["checkpoint"]} {pin}");')
                        checks.append("}")
                    self.assertTrue(checks, f"{scenario}: no binary rows")
                    program = (code + "\n#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n"
                               "static void check(bool ok, const char* what) { if (!ok) { std::printf(\"mismatch: %s\\n\", what); std::exit(1); } }\n"
                               "int main() {\n" + "\n".join(checks) + "\n}\n")
                    with tempfile.TemporaryDirectory(prefix="circuitsim-doc-rows-") as directory:
                        source, binary = Path(directory) / "rows.cpp", Path(directory) / "rows"
                        source.write_text(program)
                        subprocess.run([COMPILER, "-std=c++20", "-O1", str(source), "-o", str(binary)], check=True)
                        run = subprocess.run([str(binary)], capture_output=True, text=True)
                        self.assertEqual(run.returncode, 0, run.stdout)
                    replayed += 1
        print(f"{replayed} examples replayed against their rows")


if __name__ == "__main__":
    unittest.main()
