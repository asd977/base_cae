"""Add tet/wedge/pyramid patch tests through real legacy IIIN import and export.

The pressure faces are discovered from the imported VTK topology rather than
assuming hex face numbers. Native input connectivity remains in legacy slots.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET
from build_geotechnical_regression import read, write, clone


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('suite', type=Path)
    parser.add_argument('--driver', type=Path, required=True)
    args = parser.parse_args()
    driver = args.driver.resolve()
    coverage = read(args.suite/'coverage.json')
    seed = args.suite/'荷载对照_均匀面力'
    definitions = [
        ('E01', '四面体', 10, [[1,2,3,7],[1,3,4,7],[1,4,8,7],
                            [1,8,5,7],[1,5,6,7],[1,6,2,7]]),
        ('E02', '三棱柱', 13, [[1,2,3,5,6,7],[1,3,4,5,7,8]]),
        ('E03', '金字塔', 14, [[1,2,3,4,9],[5,8,7,6,9],[1,4,8,5,9],
                             [2,6,7,3,9],[1,5,6,2,9],[4,3,7,8,9]])]
    base_points = [(0,0,0),(2,0,0),(2,1,0),(0,1,0),
                   (0,0,1),(2,0,1),(2,1,1),(0,1,1)]
    env = os.environ.copy()
    env['PATH'] = 'C:/Qt/6.7.3/msvc2022_64/bin;' + env['PATH']
    for identifier, label, expected_type, cells in definitions:
        project = args.suite/('实体单元对照_'+label)
        project.mkdir()
        shutil.copytree(seed/'工程数据', project/'工程数据')
        data = project/'工程数据'
        xml = ET.parse(next(seed.glob('*.xml')))
        xml.getroot().find('Name').text = project.name
        xml.write(project/(project.name+'.xml'), encoding='utf-8', xml_declaration=True)
        points = base_points + ([(1,.5,.5)] if expected_type == 14 else [])
        text = f'{len(points)} 3 {len(cells)} 8 5 1 0 4 2\n7 3 0 2 0 1 0 1\n'
        text += ''.join(f'{x} {y} {z} {i+1}\n' for i,(x,y,z) in enumerate(points))
        for i, cell in enumerate(cells):
            if len(cell) == 4:
                a,b,c,d = cell
                slots = [a,b,c,c,d,d,d,d]
            elif len(cell) == 5:
                a,b,c,d,e = cell
                slots = [a,b,c,d,e,e,e,e]
            else:
                a,b,c,d,e,f = cell
                slots = [a,b,c,c,d,e,f,f]
            text += f'{i+1} ' + ' '.join(map(str,slots)) + ' 6 3 1 0 0\n'
        for path in [data/'mesh_snapshot.iiin.dat', data/'计算输入/IIIN.DAT']:
            path.write_text(text, encoding='ascii')
        tags = read(data/'mesh_map.json')
        tags['tag_sets'][0]['cell_ids'] = list(map(str, range(len(cells))))
        write(data/'mesh_map.json', tags)
        solver = read(data/'solver.json')
        node = clone(solver['items'][0], identifier+'－'+label+'均匀面力')
        solver['items'] = [node]
        write(data/'solver.json', solver)
        with (project/'mesh-face-audit.log').open('wb') as log:
            result = subprocess.run([str(driver),str(project),node['uuid'],'cpu','audit-mesh-faces'],
                                    cwd=driver.parent, env=env, stdout=log, stderr=subprocess.STDOUT,
                                    timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        if result.returncode:
            raise RuntimeError('Mesh topology audit failed: '+str(project))
        topology = read(project/'mesh-face-audit.json')
        assert set(topology['cell_types']) == {expected_type}, topology
        assert not topology['solver_launched']
        physical = read(data/'physical_field.json')
        next(n for n in physical['items'] if n['kind']=='FaceLoadPage')['face_solid'] = topology['right_face_keys']
        write(data/'physical_field.json', physical)
        case = {'id':identifier,'title':node['title'],'analysis_uuid':node['uuid'],
                'features':[label+'导入与原生面力补丁'],'depends_on':[], 'timeout_seconds':20,
                'analytic_displacement':{'x_end_m':.0002,'length_x_m':2.,'tolerance_m':2.e-7,'thermal':False}}
        coverage['projects'].append({'directory':project.name,'cases':[case]})
    write(args.suite/'coverage.json', coverage)


if __name__ == '__main__':
    main()
