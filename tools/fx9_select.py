#!/usr/bin/env python3
"""Private source-bound material selector lookup; no original engine execution.

Inputs are explicit raw Q10 source state, not inferred from effect/table names.
Archive selection is independent WDL defGSQ routing and must be supplied.
Leaves source-unwritten prior table slots and driver technique validation open.
"""
import argparse
import json
from pathlib import Path

ROOT = Path('analysis/ghidra/private-fx-evidence')
# Complete345-effect parent-generated IR is538958183 bytes including repeated
# graph views; this explicit1GiB JSON cap does not change FXO/asset parser bounds.
MAX_JSON = 1024 * 1024 * 1024
NORMAL_OPTION_SELECTORS = {5, 6, 7, 10, 15, 30, 35, 36, 37, 38, 39}


def load(path):
    size = path.stat().st_size
    if size > MAX_JSON:
        raise ValueError(f'{path}: evidence JSON extent {size} exceeds bounded {MAX_JSON}')
    return json.loads(path.read_text())


def signed32(value):
    value &= 0xffffffff
    return value - (1 << 32) if value & (1 << 31) else value


def q10mul(a, b):
    product = a * b
    return signed32((product >> 10) + ((product >> 9) & 1))


def source_selection(skills, quality_raw, shadow_raw, section_raw):
    for value in [quality_raw, shadow_raw, section_raw, *skills.values()]:
        if not isinstance(value, int) or not -(1 << 31) <= value < (1 << 31):
            raise ValueError('selector source input must be signed32 raw Q10')
    required = (3, 49, 70, 71, 93)
    if any(key not in skills for key in required):
        raise ValueError('missing actual selector input skill')
    selector_raw = skills[93]
    if selector_raw <= 0:
        return {'status': 'source_guard_not_taken', 'effect_load_called': False}
    index = selector_raw >> 10
    shadow = skills[3] % 2048 != 0 and shadow_raw >= 2048
    alpha = skills[49] != 0
    fallback = -1024
    # Source branches compare the full raw selector to integral Q10 constants,
    # whereas final array addressing is SAR(raw93,10); do not merge those rules.
    if quality_raw == 3072 and selector_raw in {v * 1024 for v in NORMAL_OPTION_SELECTORS}:
        fallback = q10mul(skills[70], skills[71])
    if selector_raw == 30 * 1024 and quality_raw in (1024, 2048) and section_raw in (0, 2048):
        fallback = 0
    if quality_raw < 0:
        return {'status': 'original_prior_table_state_required', 'effect_load_called': True,
                'index': index, 'shadow': shadow, 'alpha': alpha, 'fallback_raw': fallback}
    group = 'low_alpha' if alpha else 'low_plain'
    if quality_raw > 0:
        group = 'high_' + ('shadow_alpha' if shadow and alpha else 'shadow' if shadow else 'alpha' if alpha else 'plain')
    return {'status': 'source_selection_closed', 'effect_load_called': True, 'index': index,
            'group': group, 'shadow': shadow, 'alpha': alpha, 'fallback_raw': fallback,
            'filename_prefix': 'O' if fallback == 0 else ''}


def resolve(selection, texture_contract, effect_index, archive):
    if selection['status'] != 'source_selection_closed':
        return selection
    table = texture_contract['fx_assignment_table']
    columns = table['row_columns']
    rows = {row[0]: row for row in table['rows_in_original_assignment_order']}
    if selection['index'] not in rows:
        return dict(selection, status='original_prior_table_slot_required')
    global_name = rows[selection['index']][columns.index(selection['group'])]
    initializers = {row[0]: row for row in texture_contract['original_checker_initializer_links']['rows']}
    descriptors = {row[0]: row for row in texture_contract['shader_global_descriptor_links']['records']}
    if global_name not in initializers or global_name not in descriptors:
        raise ValueError(f'closed source initializer/descriptor missing for {global_name}')
    source_name = initializers[global_name][2]
    member = selection['filename_prefix'] + source_name
    effect = effect_index.get((archive, member))
    if effect is None:
        raise ValueError(f'actual selected member absent in explicit archive {archive}/{member}')
    return dict(selection, shader_global=global_name, string_descriptor=descriptors[global_name][2],
                string_source_pos=descriptors[global_name][3], initializer_checker_ordinal=initializers[global_name][1],
                source_filename=source_name, selected_member=member, archive=archive, member_sha256=effect['sha256'],
                graph_key=f'{archive}/{member}',
                authored_techniques=[{'name': t['name']['text'], 'passes': [p['name']['text'] for p in t['passes']]}
                                     for t in effect['techniques']],
                technique_selection='Original engine capability validation and MATERIAL.technique state not supplied; no invented first/default technique')


def selfcheck():
    skills = {3: 0, 49: 0, 70: 0, 71: 1024, 93: 30 * 1024}
    assert source_selection(skills, 1024, 0, 0)['filename_prefix'] == 'O'
    assert source_selection(skills, 1024, 0, 1024)['filename_prefix'] == ''
    skills[93] = 6 * 1024
    assert source_selection(skills, 3072, 0, 0)['filename_prefix'] == 'O'
    skills[3], skills[49] = -1024, 1
    assert source_selection(skills, 3072, 2048, 0)['group'] == 'high_shadow_alpha'
    assert source_selection(skills, -1, 2048, 0)['status'] == 'original_prior_table_state_required'
    skills[93] = 0
    assert not source_selection(skills, 3072, 2048, 0)['effect_load_called']


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--tables', type=Path, default=ROOT / 'material-tables.json')
    ap.add_argument('--texture-contract', type=Path, default=ROOT / 'texture-selector-contract.json')
    ap.add_argument('--effects', type=Path, default=ROOT / 'fx9-inventory.json')
    ap.add_argument('--table', help='exact authored mat_*.pak member; use --all-source-states for whole13 graph')
    ap.add_argument('--quality-raw', type=int)
    ap.add_argument('--shadow-raw', type=int)
    ap.add_argument('--level-section-raw', type=int)
    ap.add_argument('--entity-skill3-raw', type=int)
    ap.add_argument('--archive', choices=('shader_f1', 'shader_f2', 'shader_f3'))
    ap.add_argument('--all-source-states', action='store_true', help='enumerates explicit quality0..3,shadow off/on,entity shadowbit off/on,sections0/1/2; not observed live state')
    ap.add_argument('--output', type=Path)
    ap.add_argument('--selfcheck', action='store_true')
    args = ap.parse_args()
    if args.selfcheck:
        selfcheck()
        return
    if args.output is None:
        ap.error('--output required')
    tables, contract, inventory = load(args.tables), load(args.texture_contract), load(args.effects)
    if (tables['table_count'] != 13 or len(tables['tables']) != 13 or
            inventory['effect_count'] != 345 or len(inventory['effects']) != 345):
        raise ValueError('expected complete13-table/345-effect evidence')
    effect_index = {(e['archive'], e['member']): e for e in inventory['effects']}
    if len(effect_index) != 345:
        raise ValueError('duplicate original effect archive/member identity')
    contexts = []
    if args.all_source_states:
        # Explicit bounded source scenarios, not effect/quality filename inference.
        contexts = [(quality * 1024, shadow * 2048, section * 1024, entity * 1024, archive)
                    for quality, archive in ((0, 'shader_f1'), (1, 'shader_f1'), (2, 'shader_f2'), (3, 'shader_f3'))
                    for shadow in (0, 1) for section in (0, 1, 2) for entity in (0, 1)]
    else:
        values = (args.quality_raw, args.shadow_raw, args.level_section_raw, args.entity_skill3_raw, args.archive)
        if any(v is None for v in values) or args.table is None:
            ap.error('exact --table and all raw state/--archive inputs required, or use --all-source-states')
        contexts = [values]
    groups = []
    selected_tables = [t for t in tables['tables'] if args.table is None or t['member'] == args.table]
    if not selected_tables:
        raise ValueError('named original table not present')
    for table in selected_tables:
        for quality, shadow, section, entity, archive in contexts:
            rows = []
            for row in table['records_ordered']:
                skills = {value['skill_index']: value['raw_q10'] for value in row['skills_ordered']}
                skills[3] = entity
                selected = resolve(source_selection(skills, quality, shadow, section), contract, effect_index, archive)
                rows.append({'ordinal': row['ordinal'], 'key': row['key'], 'selection': selected})
            groups.append({'table': table['member'], 'table_sha256': table['member_sha256'],
                           'source_context': {'quality_raw': quality, 'shadow_raw': shadow,
                                              'level_section_raw': section, 'entity_skill3_raw': entity, 'archive': archive},
                           'rows_ordered': rows})
    out = {'schema_version': 1, 'groups': groups, 'group_count': len(groups),
           'source_contracts': ['texture-selector-contract.json', 'material-consumer-contract.json'],
           'contexts_are_explicit_scenarios_not_live_observations': True,
           'boundary': 'Complete authored selector->initializer->manifest effect/technique graph; no runtime entity lookup/material construction, driver validation or rendering',
           'archive_rule': 'Archive identity explicitly supplied per scenario; actual WDL defGSQ resource routing independent of GA_Shader_Seviyesi'}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, indent=2) + '\n')


if __name__ == '__main__':
    main()
