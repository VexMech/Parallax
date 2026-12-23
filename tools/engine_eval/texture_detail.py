#!/usr/bin/env python3
"""How much of the photos' fine detail does a model's texture have?

  python tools/engine_eval/texture_detail.py DATASET world|export a.obj b.obj ...

world: the model is in ARCore's frame; export: in the frame of the app's saved models.
250,000 points on the surface: the brightness step over 3 mm in the texture against the same step in the photo that sees the
point best (straight on and near). Printed per model:
  gain   contrast of the texture / contrast of the photo (1 = all). Noise counts as contrast too.
  corr   do the steps agree, i.e. is the detail in the right place? (1 = exactly)
  texel  size of a texture pixel on the surface; grey = share of the surface without a photo
"""
import sys,os,math,numpy as np
from PIL import Image
Image.MAX_IMAGE_PIXELS=None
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
def bil(im,x,y):
    h,w=im.shape; x=np.clip(x,0,w-1.001); y=np.clip(y,0,h-1.001); i=x.astype(int); j=y.astype(int); a=x-i; b=y-j
    return (im[j,i]*(1-a)+im[j,i+1]*a)*(1-b)+(im[j+1,i]*(1-a)+im[j+1,i+1]*a)*b
grey=lambda p: np.asarray(Image.open(p).convert('RGB'),np.float32)@np.array([.299,.587,.114],np.float32)
ds,world,paths=sys.argv[1],sys.argv[2]=='world',sys.argv[3:]
n,W,H=map(int,open(ds+'/state.txt').read().split()[:3])
try: yaw=float(open(ds+'/rotation.txt').read().split()[0])
except OSError: yaw=-90.0
a=math.radians(yaw); s,c=math.sin(-a),math.cos(-a)
frames=[]
for i in range(0,n,max(1,n//45)):
    b='%s/%08d'%(ds,i)
    if not os.path.exists(b+'.mat'): continue
    M=np.array(open(b+'.mat').read().split()[:16],float).reshape(4,4).T; k=open(b+'.tms').read().split(); frames.append((M,[float(x) for x in k[2:6]],grey(b+'.jpg')))
for p in paths:
    v,vt,f,ft,m,tex=obj(p)
    if not world: v=np.c_[v[:,0]*s+v[:,2]*c,v[:,1],-v[:,0]*c+v[:,2]*s]
    T=v[f]; e1=T[:,1]-T[:,0]; e2=T[:,2]-T[:,0]; N=np.cross(e1,e2); A=np.linalg.norm(N,axis=1)/2; ok=A>1e-9
    r=np.random.default_rng(1); idx=r.choice(len(f),250000,p=np.where(ok,A,0)/A[ok].sum()); q=np.sqrt(r.random(len(idx))); w=r.random(len(idx)); B=np.c_[1-q,q*(1-w),q*w]
    n3=N[idx]/(2*A[idx,None]); t1=e1[idx]/np.linalg.norm(e1[idx],axis=1,keepdims=True); t2=np.cross(n3,t1)
    P=(B[:,:,None]*T[idx]).sum(1); d=.003
    G=np.stack([e1[idx],e2[idx]],2); pin=np.linalg.pinv(G)
    def shift(t): y=(pin@t[:,:,None])[:,:,0]*d; return B+np.c_[-y.sum(1),y]
    B1,B2=shift(t1),shift(t2); good=(B1.min(1)>=0)&(B2.min(1)>=0)
    ims=[grey(x) if x else np.full((4,4),128.) for x in tex]; UV=vt[ft[idx]]
    def tx(b):
        z=(b[:,:,None]*UV).sum(1); o=np.zeros(len(idx))
        for k,im in enumerate(ims):
            g=m[idx]==k; h_,w_=im.shape; o[g]=bil(im,z[g,0]*w_-.5,(1-z[g,1])*h_-.5)
        return o
    c0=tx(B); g1=tx(B1)-c0; g2=tx(B2)-c0
    sz=np.array([im.shape[0]*im.shape[1] for im in ims])[m]; X=vt[ft]; Y=X[:,1]-X[:,0]; Z=X[:,2]-X[:,0]; ua=np.abs(Y[:,0]*Z[:,1]-Y[:,1]*Z[:,0])/2*sz; texel=1000*math.sqrt(A.sum()/ua.sum())
    best=np.zeros(len(idx)); h1=np.zeros(len(idx)); h2=h1.copy()
    for M,(cx,cy,fx,fy),im in frames:
        R=M[:3,:3]; o=M[:3,3]; q=(P-o)@R; z=q[:,2]; x=fx*q[:,0]/z+cx; y=fy*q[:,1]/z+cy; g=(z>.1)&(x>2)&(y>2)&(x<W-3)&(y<H-3)
        cz=np.full((H//24+1,W//24+1),9e9); gi=np.where(g)[0]; np.minimum.at(cz,(y[gi].astype(int)//24,x[gi].astype(int)//24),z[gi])
        view=np.abs((n3*(P-o)).sum(1))/np.linalg.norm(P-o,axis=1); sc=np.zeros(len(idx)); sc[gi]=np.where(z[gi]<cz[y[gi].astype(int)//24,x[gi].astype(int)//24]*1.06,view[gi]/z[gi],0); sc[view<.5]=0
        b=np.where(sc>best)[0]; best[b]=sc[b]
        def ph(Q): q=(Q-o)@R; return bil(im,fx*q[:,0]/q[:,2]+cx,fy*q[:,1]/q[:,2]+cy)
        z0=ph(P[b]); h1[b]=ph(P[b]+t1[b]*d)-z0; h2[b]=ph(P[b]+t2[b]*d)-z0
    u=good&(best>0); a_=np.r_[g1[u],g2[u]]; b_=np.r_[h1[u],h2[u]]; k=np.abs(np.r_[g1[u],g2[u]])
    print('%-22s gain %.2f corr %.2f texel %.2f mm grey %.1f%% | %d charts-tris, %.1f m2, %d MB'%(os.path.basename(p),np.sqrt((a_**2).mean()/(b_**2).mean()),np.corrcoef(a_,b_)[0,1],texel,100*np.mean(np.abs(c0-127.5)<1.6),len(f),A.sum(),sum(os.path.getsize(x) for x in tex if x)//2**20))
