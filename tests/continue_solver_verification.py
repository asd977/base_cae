"""Fresh bolt interaction, prestress controls and unsaturated seepage fixtures.

Native sources are read-only. Numerical runs use run_geotechnical_regression.py.
"""
import argparse
import copy
import math
import os
from pathlib import Path
import subprocess
import uuid

from audit_solver_settings import copy_project
from build_geotechnical_regression import child, clone, read, write


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--archive', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--driver', type=Path, required=True)
    a = ap.parse_args()
    a.output.mkdir(parents=True, exist_ok=False)
    driver = a.driver.resolve()
    env = os.environ.copy()
    env['PATH'] = 'C:/Qt/6.7.3/msvc2022_64/bin;' + env['PATH']
    coverage = {'projects': [], 'scope': 'Prestress controls, fresh unsaturated seepage and interior nonshared bolt; no block/GPU/method expansion'}
    ui_results = []

    def case(identifier, target, node, features):
        coverage['projects'].append(dict(directory=target.name, cases=[dict(
            id=identifier, title=identifier, analysis_uuid=node['uuid'],
            features=features, depends_on=[], timeout_seconds=90)]))

    for identifier, prestress, field in [('P0', 0, 0), ('P1', 50, 0), ('P2', 0, 1), ('P3', 50, 1), ('P4', 0, 2), ('P5', 50, 2)]:
        target = a.output / identifier
        model = copy_project(a.archive / 'bolt29b/B1', target)
        node = clone(model['items'][0], identifier)
        model['items'] = [node]
        child(node, 'CaveSupportComputation')['state']['reinforcement_field']['mode'] = field
        if field == 2:
            child(node, 'CaveSupportComputation')['state']['reinforcement_field'] = dict(
                mode=2, bar_length=.1, cable_length=.1, bar_delta_c_mpa=0,
                cable_delta_c_mpa=0, concept_stiffness=1.)
        materials = read(target / '工程数据/material.json')
        for material in materials['models']:
            if material['key'] == 'huangjinping_bar_element':
                for entry in material['entries']:
                    entry['properties']['预应力T（KN）'] = str(prestress)
        write(target / '工程数据/material.json', materials)
        write(target / '工程数据/solver.json', model)
        case(identifier, target, node, [f'bolt prestress {prestress} kN', f'equivalent reinforcement mode {field}'])

    for identifier, h0, h1 in [('U1', 4., 1.5), ('U2', 1.5, 4.)]:
        target = a.output / identifier
        model = copy_project(a.archive / 'darcy28/SE', target, ['DARCY_F'])
        node = clone(model['items'][0], identifier)
        model['items'] = [node]
        node['state'].update(compute_type=1, upstream_water_level=h0,
                             downstream_water_level=h1, iter=300)
        for boundary in node['children']:
            if boundary['type'] in ('SeepageBoundaryUpstreamWater', 'SeepageBoundaryDownstreamWater'):
                h = h0 if 'Upstream' in boundary['type'] else h1
                boundary['state'].update(water_level=h, head=h,
                    water_level_curve=[{'time': 0., 'head': h}, {'time': .2, 'head': h}])
        write(target / '工程数据/solver.json', model)
        case(identifier, target, node, ['fresh partially saturated anisotropic seepage', 'reversed head comparison'])

    base = dict(placement_mode=0, definition_mode=1, start=[4., 0., 0.], end=[8., 2., 2.],
                length=math.sqrt(24), direction=[4., 2., 2.], installation_layer=-1,
                array_mode=0, array_count=1, array_spacing=1., array_axis=1)
    manual = dict(state=base, expected_bars=1, picked_points=[
        {'target': 'start', 'xyz': base['start']}, {'target': 'end', 'xyz': base['end']}])
    direction = copy.deepcopy(manual)
    direction['state'].update(definition_mode=0, end=[8., 0., 0.], length=4., direction=[1., 0., 0.])
    direction['picked_points'][1] = {'target': 'direction', 'xyz': [8., 0., 0.]}
    definitions = [('K1', manual), ('K2', direction)]
    for identifier, whole, interval, reverse, count in [
            ('S1', False, 1, 0, 1), ('S2', False, 1, 1, 1),
            ('S3', True, 1, 0, 24), ('S4', True, 2, 0, 6)]:
        state = dict(base, placement_mode=1, surface_length=4., surface_whole_face=whole,
                     surface_grid_interval_u=interval, surface_grid_interval_v=interval,
                     surface_direction_mode=reverse)
        definitions.append((identifier, dict(state=state, expected_bars=count, surface_face=[0, 0])))
    interior = copy.deepcopy(manual)
    interior.pop('picked_points')
    interior['state'].update(start=[4.5, .5, .5], end=[7., 1.5, 1.5])
    definitions.append(('C1', interior))

    for identifier, definition in definitions:
        target = a.output / identifier
        model = copy_project(a.archive / 'ss28/native/CA', target, ['CT31'])
        node = clone(model['items'][0], identifier)
        model['items'] = [node]
        support = child(node, 'CaveSupportComputation')
        support['state']['cases'][0]['if_j1toa'] = '1'
        support['state']['reinforcement_field'] = dict(mode=1, formula=1, actual_stiffness=1.05)
        write(target / '工程数据/solver.json', model)
        write(target / 'bolt-workflow-definition.json', {'placements': [definition]})
        with (target / 'placement-driver.log').open('wb') as output:
            run = subprocess.run([str(driver), str(target), node['uuid'], 'cpu', 'audit-bolt-workflow'],
                cwd=driver.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
                timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
        path = target / 'bolt-workflow-audit.json'
        report = read(path) if path.exists() else {'passed': False}
        ui_results.append(dict(id=identifier, returncode=run.returncode, **report))
        write(a.output / 'interaction-results.json', {'cases': ui_results})
        print(identifier, 'interaction', report['passed'], flush=True)
        if identifier == 'C1':
            case(identifier, target, node, ['nonshared bolt endpoints strictly inside solid cells'])
    # Start with a free constraint page; the actual button fills flags and picks.
    target = a.output / 'C2'
    model = copy_project(a.output / 'C1', target)
    node = clone(model['items'][0], 'C2')
    model['items'] = [node]
    write(target / '工程数据/solver.json', model)
    field = read(target / '工程数据/physical_field.json')
    field['items'].append(dict(uuid='{' + str(uuid.uuid4()) + '}', title='嵌入杆端点专用标记',
        kind='DisplacementConstraint', domain='DisplacementConstraintWidget',
        page_data=dict(ux='1', uy='1', uz='1')))
    write(target / '工程数据/physical_field.json', field)
    with (target / 'suspended-button-driver.log').open('wb') as output:
        run = subprocess.run([str(driver), str(target), node['uuid'], 'cpu', 'audit-bolt-suspended'],
            cwd=driver.parent, env=env, stdout=output, stderr=subprocess.STDOUT,
            timeout=45, creationflags=subprocess.CREATE_NO_WINDOW)
    if run.returncode:
        raise RuntimeError('Suspended-node button check failed; see driver log')
    case('C2', target, node, ['same nonshared bolt after actual suspended-node button'])
    target = a.output / 'C3'
    model = copy_project(a.output / 'C2', target)
    node = clone(model['items'][0], 'C3')
    model['items'] = [node]
    write(target / '工程数据/solver.json', model)
    materials = read(target / '工程数据/material.json')
    for material in materials['models']:
        if material['key'] == 'huangjinping_bar_element':
            for entry in material['entries']:
                entry['properties']['杆面积（m2）'] = str(2 * float(entry['properties']['杆面积（m2）']))
    write(target / '工程数据/material.json', materials)
    case('C3', target, node, ['doubled embedded bar cross-section response'])
    target = a.output / 'C4'
    model = copy_project(a.output / 'C2', target)
    node = clone(model['items'][0], 'C4')
    model['items'] = [node]
    write(target / '工程数据/solver.json', model)
    materials = read(target / '工程数据/material.json')
    for material in materials['models']:
        if material['key'] == 'huangjinping_bar_element':
            for entry in material['entries']:
                for key in ['变模E1,E2（GPa）', '屈服后变模E2（GPa）']:
                    entry['properties'][key] = str(2 * float(entry['properties'][key]))
    write(target / '工程数据/material.json', materials)
    case('C4', target, node, ['doubled bar E with unchanged equivalent field'])
    write(a.output / 'coverage.json', coverage)


if __name__ == '__main__':
    main()
