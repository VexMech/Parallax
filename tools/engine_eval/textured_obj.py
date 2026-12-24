"""Reads a textured OBJ: vertices, UVs, triangles, UV triangles, texture of each, texture files."""
import os
import numpy as np

def obj(p):
    v=[];vt=[];f=[];ft=[];m=[];cur='';mats={};d=os.path.dirname(p)
    for l in open(p,errors='replace'):
        if l[:2]=='v ': v.append(l.split()[1:4])
        elif l[:3]=='vt ': vt.append(l.split()[1:3])
        elif l[:2]=='f ':
            t=[x.split('/') for x in l.split()[1:4]]; f.append([int(x[0])-1 for x in t]); ft.append([int(x[1])-1 for x in t]); m.append(cur)
        elif l.startswith('usemtl'): cur=l.split(None,1)[1].strip()
        elif l.startswith('mtllib'):
            k=''
            for q in open(os.path.join(d,l.split(None,1)[1].strip())):
                if q.startswith('newmtl'): k=q.split(None,1)[1].strip()
                elif q.startswith('map_Kd'): mats[k]=os.path.join(d,q.split(None,1)[1].strip())
    u=sorted(set(m)); return np.array(v,float),np.array(vt,float),np.array(f),np.array(ft),np.array([u.index(x) for x in m]),[mats.get(x) for x in u]
