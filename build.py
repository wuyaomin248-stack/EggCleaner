"""Build with the existing MinGW compiler and Cabbird public SDK; no game input is modified."""
from pathlib import Path
import argparse
import ctypes
import hashlib
import json
import re
import shutil
import subprocess
import pefile

ROOT = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--sdk', type=Path, default=ROOT.parent / 'Cabbird-1.2.1/include')
    args = parser.parse_args()
    sdk = args.sdk if (args.sdk / 'cabbird/sdk/cabbird_sdk.h').is_file() else ROOT / 'sdk/include'
    assert (sdk / 'cabbird/sdk/cabbird_sdk.h').is_file(), 'Provide --sdk with the public SDK include directory'
    compiler = shutil.which('gcc')
    assert compiler, 'Installed MinGW gcc not found'
    lua = (ROOT / 'clean.lua').read_text(encoding='utf-8')
    (ROOT / 'clean_script.h').write_text('/* Generated from clean.lua. */\nstatic const char clean_script[]=\n' + '\n'.join(json.dumps(x) for x in lua.splitlines(keepends=True)) + ';\n', encoding='utf-8', newline='\n')
    inputs = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in [*ROOT.glob('*'), *ROOT.glob('locales/*.json'), *ROOT.glob('tests/*')] if p.is_file()}
    out = ROOT / 'out/EggCleaner'
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run([compiler, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-shared', '-nostartfiles', '-Wl,--entry,0,--no-insert-timestamp,--image-base,0x1d1000000', '-static-libgcc', '-I', str(sdk), str(ROOT / 'plugin.c'), '-o', str(out / 'plugin.dll'), '-lkernel32', '-lmsvcrt', '-lm'], check=True)
    source = (ROOT / 'plugin.c').read_text(encoding='utf-8')
    locale = json.loads((ROOT / 'locales/zh-CN.json').read_text(encoding='utf-8'))
    assert locale['schemaVersion'] == 1 and locale['locale'] == 'zh-CN'
    messages = locale['messages']
    keys = re.findall(r'"([^"]+)"', re.search(r'keys\[WORDS\]=\{(.*?)\};', source, re.S)[1])
    assert keys and all(messages.get(k) for k in keys)
    fallbacks = re.findall(r'"([^"]+)"', re.search(r'fallbacks\[WORDS\]=\{(.*?)\};', source, re.S)[1])
    assert len(keys) == len(fallbacks)
    for key, value in zip(keys, fallbacks):
        assert set(re.findall(r'\{[0-7]\}', value)) == set(re.findall(r'\{[0-7]\}', messages[key])), key
    for key, expected in {'result.summary': {'{0}', '{1}', '{2}'}, 'result.request': {'{0}', '{1}', '{2}'}, 'result.page': {'{0}', '{1}'}}.items():
        assert set(re.findall(r'\{[0-7]\}', messages[key])) == expected
    assert not re.search(r'[\u4e00-\u9fff]', source)
    manifest = json.loads((ROOT / 'manifest.json').read_text(encoding='utf-8'))
    assert manifest['id'] == 'local.egg-cleaner' and manifest['version'] == '0.1.1'
    with pefile.PE(str(out / 'plugin.dll')) as pe:
        assert pe.FILE_HEADER.Machine == 0x8664 and pe.OPTIONAL_HEADER.AddressOfEntryPoint == 0
        assert pe.OPTIONAL_HEADER.DATA_DIRECTORY[9].VirtualAddress == 0
        assert [s.name for s in pe.DIRECTORY_ENTRY_EXPORT.symbols] == [b'CabbirdPluginEntryV1']
        for entry in pe.DIRECTORY_ENTRY_IMPORT:
            name = entry.dll.decode()
            assert name.lower() in {'kernel32.dll', 'msvcrt.dll'} or name.lower().startswith('api-ms-win-crt-'), name
            dll = ctypes.WinDLL(name, winmode=0x800)
            for item in entry.imports:
                assert item.name
                getattr(dll, item.name.decode())
    shutil.copyfile(ROOT / 'manifest.json', out / 'manifest.json')
    shutil.copytree(ROOT / 'locales', out / 'locales', dirs_exist_ok=True)
    for name, digest in inputs.items():
        assert hashlib.sha256(Path(name).read_bytes()).hexdigest() == digest, name
    result = {'version': manifest['version'], 'package': str(out), 'dll_bytes': (out / 'plugin.dll').stat().st_size, 'dll_sha256': hashlib.sha256((out / 'plugin.dll').read_bytes()).hexdigest(), 'strict_compile': 'passed', 'pe_imports': 'passed', 'localization': 'passed', 'inputs': inputs}
    (ROOT / 'out/build-result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps({k: v for k, v in result.items() if k != 'inputs'}, indent=2))


if __name__ == '__main__':
    main()
