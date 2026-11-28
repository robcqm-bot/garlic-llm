"""Compare actual PTOK C encoding with a local official tokenizer, preserving input bytes."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def input_ids(value):
    if hasattr(value, 'keys'):
        value = value['input_ids']
    return value[0] if value and isinstance(value[0], list) else value


def compare(probe, asset, official, source, out):
    from transformers import AutoTokenizer
    out = Path(out)
    out.mkdir(parents=True, exist_ok=False)
    tokenizer = AutoTokenizer.from_pretrained(official, local_files_only=True)

    def encode(text):
        # write_text() translates LF to CRLF on Windows and invalidates this comparison.
        path = out / 'input.txt'
        path.write_bytes(text.encode('utf-8'))
        result = subprocess.check_output([str(Path(probe).resolve()), str(Path(asset).resolve()), str(path.resolve())], text=True).strip()
        return [int(x) for x in result.split(',')] if result else []

    def native(messages):
        ids = []
        for m in messages:
            ids += [248045] + encode(m['role']) + encode('\n') + encode(m['content']) + [248046] + encode('\n')
        return ids + [248045] + encode('assistant\n') + [248068] + encode('\n\n') + [248069] + encode('\n\n')

    rows = []
    for path in sorted(Path(source).glob('*-base.json')):
        messages = json.loads(path.read_text(encoding='utf-8'))['messages']
        a = native(messages)
        b = input_ids(tokenizer.apply_chat_template(messages, tokenize=True, enable_thinking=False, add_generation_prompt=True))
        rows.append({'id': path.stem, 'equal': a == b, 'native_ids': a, 'official_ids': b})
    for text in ['áéíóú ñ ≥ ≤ → 4.6 1000 10%', 'e\u0301 δ ۱۲٣ ²³', 'JSON {"x":12}\n\nHello!', 'assistant\n']:
        a, b = encode(text), tokenizer.encode(text, add_special_tokens=False)
        rows.append({'text': text, 'equal': a == b, 'native_ids': a, 'official_ids': b})
    result = {'kind': 'byte_preserving_tokenizer_parity', 'asset_sha256': hashlib.sha256(Path(asset).read_bytes()).hexdigest(), 'cases': rows,
              'limits': ['Eight benchmark prompts and four stress strings, not exhaustive Unicode parity', 'Combining mark handling differs; do not infer a benchmark failure without a matching input']}
    (out / 'report.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps([{'id': x.get('id', x.get('text')), 'equal': x['equal']} for x in rows], ensure_ascii=False))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ['probe', 'asset', 'official', 'source', 'out']:
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    compare(a.probe, a.asset, a.official, a.source, a.out)
