"""Eight native 2D beam load types; known analytical tip values where defined.

Type 4 is explicitly unsupported by native FG1D2N_2DBEAM and is not counted as
a supported numerical test. Type 5 has only interface/finite-result acceptance.
"""
import argparse
import copy
from pathlib import Path
import shutil
import xml.etree.ElementTree as ET
from build_geotechnical_regression import read,write,clone

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('suite',type=Path);a=ap.parse_args()
    seed=a.suite/'梁边界对照_梁均布荷载';coverage=read(a.suite/'coverage.json')
    L=2.;position=.5;P=1000.;EI=2.e7;EA=2.e9
    references={
        1:[0.,-P*position**2*(3*L-position)/(6*EI),-P*position**2/(2*EI)],
        2:[0.,P*position*(2*L-position)/(2*EI),P*position/EI],
        3:[-P*position/EA,0.,0.],
        6:[0.,-P*L**4/(8*EI),-P*L**3/(6*EI)],
        7:[0.,-P*position**3*(4*L-position)/(24*EI),-P*position**3/(6*EI)],
        8:[0.,-11*P*L**4/(120*EI),-P*L**3/(8*EI)],
        9:[0.,-P*L**4/(30*EI),-P*L**3/(24*EI)]}
    for kind in [1,2,3,5,6,7,8,9]:
        identifier=f'L{kind:02d}';target=a.suite/f'梁荷载类型_{kind}';target.mkdir();shutil.copytree(seed/'工程数据',target/'工程数据')
        xml=ET.parse(next(seed.glob('*.xml')));xml.getroot().find('Name').text=target.name;xml.write(target/(target.name+'.xml'),encoding='utf-8',xml_declaration=True)
        physical=read(target/'工程数据/physical_field.json');load=next(x for x in physical['items'] if x['kind']=='BeamLoadPage')
        load['page_data'].update(spinBoxLDTYPE=kind,doubleSpinBoxA=position,doubleSpinBoxP=P)
        write(target/'工程数据/physical_field.json',physical)
        project=read(target/'工程数据/solver.json');n=clone(project['items'][0],identifier+'－二维梁类型'+str(kind));project['items']=[n];write(target/'工程数据/solver.json',project)
        case={'id':identifier,'title':n['title'],'analysis_uuid':n['uuid'],'features':['二维梁荷载类型'+str(kind)],'depends_on':[],
            'timeout_seconds':20,'result_status':'not_run','status':'prepared_not_run','blockers':[]}
        if kind in references:
            case['analytic_displacement']={'field':'planar_beam','loading':'tip_reference','expected_free':references[kind],
                'length_x_m':L,'flexural_rigidity_Nm2':EI,'load':P,'tolerance_m':2e-8,'tolerance_rad':2e-8}
        coverage['projects'].append({'directory':target.name,'cases':[case],'seed':'two-node elastic cantilever'})
    write(a.suite/'coverage.json',coverage)
    write(a.suite/'beam_load_type_references.json',{'L':L,'position':position,'EI':EI,'EA':EA,'force_or_intensity':P,'tip_references':references,
        'unsupported_native_types':[4],'finite_output_only_types':[5],'native_source':'D:/NASGEWIN64/B_VICSUB/CAE09.f90: FG1D2N_2DBEAM and FLTYPE'})

if __name__=='__main__':main()
