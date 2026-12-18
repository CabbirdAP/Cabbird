# Generates plugins/KiboRelease/assets/names.json from the tables of the game.
#
# usage: python -I gen_names.py <data dir> <output json>
#
# <data dir> holds JP/tables and CN/tables, the tables of the Japanese and the
# Chinese client as JSON: pet.json, home_labor_type.json and home_talent.json,
# each {"rows": [...], "texts": {"ja-JP"|"zh-CN": {text id: text}}}.  A text
# column holds a text id, or several joined by "|" that are the same text.
# zh-TW is converted from zh-CN with OpenCC s2tw
# (pip package opencc-python-reimplemented), and then the characters of
# TW_CHARACTERS are put into the form Taiwan writes them in.
#
# The asset of 1.1.0 was made from the JP PC client 1.0.2 (resources 3075915)
# and the CN Android client 1.0.1 (resources 3292500).
import json
import sys
from pathlib import Path

import opencc

base = Path(sys.argv[1])
out = Path(sys.argv[2])
to_tw = opencc.OpenCC('s2tw')
# s2tw writes 巖 for 岩 and 粘 for 黏, and Taiwan writes them as 岩 and 黏
# (巖甲蜥, 霧粘蛙).
TW_CHARACTERS = str.maketrans({'巖': '岩', '粘': '黏'})


def table(region, name):
    return json.loads((base / region / 'tables' / f'{name}.json').read_text(encoding='utf-8'))


def resolve(t, lang, key):
    texts = t['texts'][lang]
    for part in str(key or '').split('|'):
        text = texts.get(part.strip(), '').strip()
        if text:
            return text
    return ''


def names(region, lang):
    pet = table(region, 'pet')
    result = {'pet': {}, 'pet_color': {}, 'pet_sp': {}}
    for row in pet['rows']:
        for kind, column in (('pet', 'name'), ('pet_color', 'petColorName'), ('pet_sp', 'nameSp')):
            text = resolve(pet, lang, row.get(column))
            if text:
                result[kind][str(row['id'])] = text
    for kind, name, idcol, textcol in (('labor', 'home_labor_type', 'id', 'name'),
                                       ('talent', 'home_talent', 'talentId', 'talentName')):
        t = table(region, name)
        result[kind] = {}
        for row in t['rows']:
            text = resolve(t, lang, row.get(textcol))
            if text:
                result[kind][str(row[idcol])] = text
    return result


cn = names('CN', 'zh-CN')
document = {
    'ja-JP': names('JP', 'ja-JP'),
    'zh-CN': cn,
    'zh-TW': {kind: {k: to_tw.convert(v).translate(TW_CHARACTERS) for k, v in rows.items()}
              for kind, rows in cn.items()},
}
out.write_text(json.dumps(document, ensure_ascii=False, indent=1, sort_keys=True) + '\n', encoding='utf-8', newline='\n')
for lang, kinds in document.items():
    print(lang, {k: len(v) for k, v in kinds.items()})
