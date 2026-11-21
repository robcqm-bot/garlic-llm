"""Curated toy implementations, public examples and independent held-out checks.

Only instructions go to the mock worker. Answers and held-out checks stay here.
The deliberately wrong answers test the evaluator, not a model's actual quality.
"""

TASKS = [
    dict(id="uint", language="python",
         instruction="Implement parse_uint(text, limit): accept nonempty ASCII digits only, reject signs, whitespace and other characters with ValueError. Return int <= limit, otherwise ValueError. Add unittest examples for '12' and ''.",
         good="def parse_uint(text, limit):\n    if not text or any(c not in '0123456789' for c in text):\n        raise ValueError('digits required')\n    n = int(text)\n    if n > limit:\n        raise ValueError('limit')\n    return n\n",
         bad="def parse_uint(text, limit):\n    n = int(text)\n    if n < 0 or n > limit:\n        raise ValueError('limit')\n    return n\n",
         bad_profile="mock_baseline",
         public="import unittest\nfrom solution import parse_uint\nclass TestExample(unittest.TestCase):\n    def test_example(self):\n        self.assertEqual(parse_uint('12', 12), 12)\n        with self.assertRaises(ValueError):\n            parse_uint('', 10)\n",
         heldout="from solution import parse_uint\nassert parse_uint('000', 0) == 0\nassert parse_uint('4294967295', 4294967295) == 4294967295\nfor s in ['+1', ' 1', '1 ', '-0', '1_0', '\\u0661', '13']:\n    try:\n        parse_uint(s, 12)\n    except ValueError:\n        pass\n    else:\n        raise AssertionError(repr(s))\n"),
    dict(id="config", language="python",
         instruction="Implement parse_config(text): parse LF/CRLF key=value lines, strip surrounding spaces, skip blank lines and lines whose stripped form starts #. Reject empty keys, missing = and duplicate keys with ValueError. Values may contain =. Return dict. Add unittest for 'a=one=two' and missing separator.",
         good="def parse_config(text):\n    out = {}\n    for line in text.splitlines():\n        line = line.strip()\n        if not line or line.startswith('#'):\n            continue\n        if '=' not in line:\n            raise ValueError('separator')\n        k, v = (s.strip() for s in line.split('=', 1))\n        if not k or k in out:\n            raise ValueError('key')\n        out[k] = v\n    return out\n",
         bad="def parse_config(text):\n    out = {}\n    for line in text.splitlines():\n        line = line.strip()\n        if not line or line.startswith('#'):\n            continue\n        if '=' not in line:\n            raise ValueError('separator')\n        k, v = (s.strip() for s in line.split('=', 1))\n        if not k:\n            raise ValueError('key')\n        out[k] = v\n    return out\n",
         bad_profile="mock_lora_candidate",
         public="import unittest\nfrom solution import parse_config\nclass TestExample(unittest.TestCase):\n    def test_example(self):\n        self.assertEqual(parse_config('a=one=two'), {'a':'one=two'})\n        with self.assertRaises(ValueError):\n            parse_config('missing')\n",
         heldout="from solution import parse_config\nassert parse_config(' #note\\r\\n a = x \\r\\nb=\\n') == {'a':'x','b':''}\nfor s in ['a=1\\na=2', 'a=1\\n a =2', '=value', 'broken']:\n    try:\n        parse_config(s)\n    except ValueError:\n        pass\n    else:\n        raise AssertionError(s)\n"),
    dict(id="frames", language="python",
         instruction="Implement complete_lines(chunks): input list of bytes chunks; return (lines, remainder). Split only at LF, remove one CR immediately before LF, preserve other CR and final unterminated bytes. Include unittest for [b'a\\nb'] yielding ([b'a'], b'b').",
         good="def complete_lines(chunks):\n    parts = b''.join(chunks).split(b'\\n')\n    return [p[:-1] if p.endswith(b'\\r') else p for p in parts[:-1]], parts[-1]\n",
         bad="def complete_lines(chunks):\n    parts = b''.join(chunks).replace(b'\\r', b'').split(b'\\n')\n    return parts[:-1], parts[-1]\n",
         bad_profile="mock_baseline",
         public="import unittest\nfrom solution import complete_lines\nclass TestExample(unittest.TestCase):\n    def test_example(self):\n        self.assertEqual(complete_lines([b'a\\nb']), ([b'a'], b'b'))\n",
         heldout="from solution import complete_lines\nassert complete_lines([]) == ([], b'')\nassert complete_lines([b'a\\r', b'\\n\\n', b'b\\rc']) == ([b'a',b''], b'b\\rc')\nassert complete_lines([b'a\\rb\\n']) == ([b'a\\rb'], b'')\nassert complete_lines([b'\\xff\\n\\r']) == ([b'\\xff'], b'\\r')\n"),
    dict(id="sat_add", language="c99",
         instruction="Implement uint32_t sat_add(uint32_t a,uint32_t b) in solution.c, saturating overflow at UINT32_MAX without signed overflow. Add a C test main in test_solution.c including solution.c for 1+2=3 and 0+0=0.",
         good="#include <stdint.h>\nuint32_t sat_add(uint32_t a, uint32_t b) {\n    return b > UINT32_MAX - a ? UINT32_MAX : a + b;\n}\n",
         bad="#include <stdint.h>\nuint32_t sat_add(uint32_t a, uint32_t b) {\n    return a + b;\n}\n",
         bad_profile="mock_baseline",
         public='#include <assert.h>\n#include "solution.c"\nint main(void) {\n    assert(sat_add(1,2)==3);\n    assert(sat_add(0,0)==0);\n    return 0;\n}\n',
         heldout='#include <stdint.h>\n#include "solution.c"\nint main(void) {\n    if (sat_add(UINT32_MAX,1)!=UINT32_MAX) return 1;\n    if (sat_add(UINT32_MAX,UINT32_MAX)!=UINT32_MAX) return 2;\n    if (sat_add(UINT32_MAX-7,7)!=UINT32_MAX) return 3;\n    if (sat_add(0,UINT32_MAX)!=UINT32_MAX) return 4;\n    if (sat_add(123,456)!=579) return 5;\n    return 0;\n}\n'),
]
