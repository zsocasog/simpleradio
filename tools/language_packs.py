"""Generate flash-resident firmware strings from the installed web dictionaries."""
import json
import re


def read_pack(path, legacy_header=None):
    text = path.read_text(encoding='utf-8')
    marker = re.search(r'^\s*const\s+radio\s*=\s*', text, re.MULTILINE)
    if marker:
        # Read data only. Building a contributed translation never executes JavaScript.
        try:
            pack = json.JSONDecoder().raw_decode(text, marker.end())[0]
        except json.JSONDecodeError as error:
            raise ValueError(f'{path.name}:{error.lineno}: {error.msg}') from error
        if not isinstance(pack, dict):
            raise ValueError(f'{path.name}: radio must be a JSON object')
        return pack
    if legacy_header and legacy_header.is_file():
        # Earlier releases shipped the LCD translations in a separate C++ header.
        text = legacy_header.read_text(encoding='utf-8')
        fields = {k: json.loads(v) for k, v in re.findall(
            r'static constexpr const char\* (\w+)\s*=\s*("(?:\\.|[^"\\])*");', text)}
        arrays = {k: json.loads('[' + v + ']') for k, v in re.findall(
            r'(MONTHS|DAYS)\[\]\s*=\s*\{([^}]+)\}', text)}
        return dict(code=fields.pop('LANGUAGE_CODE'), name=fields.pop('LANGUAGE_NAME', path.stem),
                    strings=fields, months=arrays['MONTHS'], weekdays=arrays['DAYS'])
    raise ValueError(f'{path.name}: copy the radio metadata from data/i18n/template.js')


def language_packs(root):
    folder = root / 'data/i18n'
    template = read_pack(folder / 'template.js')['strings']
    keys = template.keys()
    result = {}
    for path in sorted(folder.glob('*.js')):
        code = path.stem
        if code == 'template' or not re.fullmatch(r'[a-z]{2,3}(?:[-_][a-zA-Z0-9]+)*', code):
            continue
        pack = read_pack(path, root / 'src/i18n' / f'lang_{code}.h')
        if pack.get('code') != code or not isinstance(pack.get('name'), str) or not pack['name'].strip():
            raise ValueError(f'{path.name}: set the native language name and use code "{code}"')
        # Older contributed packs predate the optional touch UI. Fill those
        # labels from the template while continuing to validate the original keys.
        if isinstance(pack.get('strings'), dict):
            for key in keys - pack['strings'].keys():
                if key.startswith('TOUCH_'):
                    pack['strings'][key] = template[key]
        if not isinstance(pack.get('strings'), dict) or pack['strings'].keys() != keys:
            raise ValueError(f'{path.name}: check the firmware keys against template.js')
        for field, length in [('months', 12), ('weekdays', 7)]:
            if not isinstance(pack.get(field), list) or len(pack[field]) != length:
                raise ValueError(f'{path.name}: {field} must contain {length} names')
        if not all(isinstance(s, str) and s.strip() for s in
                   [*pack['strings'].values(), *pack['months'], *pack['weekdays']]):
            raise ValueError(f'{path.name}: missing firmware translation')
        result[code] = pack
    return result


def generate_languages(root, output, default):
    packs = language_packs(root)
    if default not in packs:
        raise ValueError(f'Missing default language file for {default}')
    keys = list(read_pack(root / 'data/i18n/template.js')['strings'])
    header = ['#pragma once', '#include <stdint.h>', 'namespace I18n {', 'struct Language {',
              '  const char* LANGUAGE_CODE;', '  const char* LANGUAGE_NAME;',
              *(f'  const char* {key};' for key in keys),
              '  const char* months[12];', '  const char* weekdays[7];',
              '  const char* month(uint8_t i) const { return i < 12 ? months[i] : ""; }',
              '  const char* weekday(uint8_t i) const { return i < 7 ? weekdays[i] : ""; }', '};', '}']
    registry = ['constexpr Pack packs[] = {']
    def quote(text):
        return json.dumps(text, ensure_ascii=False)

    for code, pack in packs.items():
        values = [quote(code), quote(pack['name']), *(quote(pack['strings'][key]) for key in keys)]
        for dates in (pack['months'], pack['weekdays']):
            values.append('{' + ', '.join(map(quote, dates)) + '}')
        registry += [f'  {{"/i18n/{code}.js", {{', '    ' + ',\n    '.join(values), '  }},']
    registry += ['};', f'constexpr size_t defaultIndex = {list(packs).index(default)};']
    output.mkdir(parents=True, exist_ok=True)
    for name, lines in [('radio_language_strings.h', header), ('radio_language_packs.inc', registry)]:
        path = output / name
        content = '\n'.join(lines) + '\n'
        if not path.exists() or path.read_text(encoding='utf-8') != content:
            path.write_text(content, encoding='utf-8')
