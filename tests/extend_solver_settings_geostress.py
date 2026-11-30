"""Nonzero outer traction and correctly typed 2D/3D measured regression fixtures."""
import argparse
import copy
from pathlib import Path
import uuid
from audit_solver_settings import copy_project
from build_geotechnical_regression import read,write,clone,child
from build_solver_settings_cases import mesh_boundaries


def regression_side_faces(node,data):
    faces,_,points=mesh_boundaries(data);geo=child(node,'GeoStressRegressionAnalysis')
    sides=[c for c in geo['children'] if c['type']=='GeoStressRegressionSideFace']
    # Independent horizontal pressure load cases; inherited gravity-only
    # fixtures selected both X faces with Z constraints, a singular basis.
    for axis,side in enumerate(sides[:len(points[0])-1]):
        state=side['state'];state.update(idir=str(axis+1),gama='2500',height='40',pgrout='0')
        state.update(picked_faces=faces[str(axis)+'1'] if len(points[0])==3 else [],
                     picked_edges=faces[str(axis)+'1'] if len(points[0])==2 else [])


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path)
    ap.add_argument('--previous-suite',type=Path,required=True);a=ap.parse_args();coverage=read(a.suite/'coverage.json')
    path=a.suite/'CA/工程数据/solver.json';s=read(path)
    node=next(n for n in s['items'] if n['title'].startswith('GR1'))
    child(node,'GeoStressRegressionAnalysis')['state']['calc_mode']=1
    regression_side_faces(node,a.suite/'CA/工程数据')
    ca=next(p for p in coverage['projects'] if p['directory']=='CA')
    next(c for c in ca['cases'] if c['id']=='GR1').update(expected_geo_mode=1,minimum_geo_points=6)
    extra=clone(node,'GF1－非零地应力外面力');geo=child(extra,'GeoStressRegressionAnalysis')
    geo['state'].update(calc_mode=0,**{'lambda':'.5'})
    force=child(geo,'GeoStressRegressionOuterForce');force['state'].update(fx='0',fy='0',fz='-.001')
    s['items'].append(extra);ca['cases'].append(dict(id='GF1',title=extra['title'],analysis_uuid=extra['uuid'],features=['自重侧压力系数与非零外面力'],depends_on=[],initial_geostress=True,expected_geo_mode=0,expected_geo_force=1))
    write(path,s)
    target=a.suite/'CP';s=copy_project(a.previous_suite/'洞室_二维边界对照',target,['P01']);node=clone(s['items'][0],'GR2－二维实测多元回归')
    geo=child(node,'GeoStressRegressionAnalysis');geo['state']['calc_mode']=1
    lines=(target/'工程数据/mesh_snapshot.iiin.dat').read_text('ascii').splitlines();nn=int(lines[0].split()[0]);points=[list(map(float,row.split()[:2])) for row in lines[2:nn+2]]
    rows=[]
    for i in sorted({0,nn//5,2*nn//5,3*nn//5,4*nn//5,nn-1}):
        p=points[i];rows.append(dict(node_id=str(i+1),pid=i,x=str(p[0]),y=str(p[1]),z='0',sgx='.5',sgy='.4',sgz='0',txy='.02',tyz='0',tzx='0'))
    geo['children'].append(dict(uuid='{'+str(uuid.uuid4())+'}',type='GeoStressRegressionMeasurePoint',title='实测点',state={'measure_points':rows},children=[]))
    regression_side_faces(node,target/'工程数据')
    s['items']=[node];write(target/'工程数据/solver.json',s)
    coverage['projects'].append(dict(directory='CP',cases=[dict(id='GR2',title=node['title'],analysis_uuid=node['uuid'],features=['二维多元实测回归'],depends_on=[],initial_geostress=True,expected_geo_mode=1,minimum_geo_points=len(rows))]))
    write(a.suite/'coverage.json',coverage)


if __name__=='__main__':main()
