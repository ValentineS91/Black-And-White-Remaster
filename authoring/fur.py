import numpy as np
from scipy.spatial import cKDTree
import skinned_format as sf


def unit(x):
    return x/np.maximum(np.linalg.norm(x,axis=-1,keepdims=True),1.e-8)


def design(name,part,centers,normals):
    x,y,z=centers.T
    side=abs(x)
    if name in ('bear','polar_bear'):
        if part==0:
            ok=(y>36)&(side>6)&(side<18)&(normals[:,1]>-.3)
            aim=np.stack([x*.064,-.64+0*x,.36+0*x],1)
            length,spacing=2.21,.45
        else:
            neck=(y>34)&(y<49)&(z>-8.6)&(normals[:,1]>-.67)
            cheek=(y>48)&(y<54.3)&(side>2.3)&(z>-7.3)&(z<-1.3)&(normals[:,1]>-.5)
            ok=neck|cheek
            aim=np.stack([x*.075,-1+0*x,np.where(cheek,.55,.23)],1)
            length,spacing=2.21,.405
    elif name in ('ape','gorilla','chimp','mandrill'):
        if part==0:
            ok=(y>40)&(y<48.7)&(side>2.65)&(z>-6.2)&(normals[:,1]>-.7)
            aim=np.stack([x*.16,-.88+0*x,.62+0*x],1)
            length,spacing=(1.36,.27) if name!='mandrill' else (1.91,.32)
        else:
            ok=(y>29)&(y<45)&(side<23)&(normals[:,1]>-.36)&((side>5)|(z>0))
            aim=np.stack([x*.075,-.74+0*x,.23+0*x],1)
            length,spacing={'gorilla':(2.65,.53),'chimp':(1.82,.42),
                            'ape':(2.06,.45),'mandrill':(1.97,.41)}[name]
    elif name in ('lion','wolf','leopard','tiger'):
        if part==0:
            ok=(y>52)&(z>-13)&(side<22)&(normals[:,1]>-.45)
            aim=np.stack([x*.058,-1+0*x,.53+0*x],1)
            length,spacing={'lion':(4.2,.94),'wolf':(3.65,.76),
                            'tiger':(2.4,.74),'leopard':(1.86,.66)}[name]
        else:
            ok=(y>64)&(y<81)&(side>5.5)&(z>-22)&(z<-7)&(normals[:,1]>-.74)
            aim=np.stack([x*.071,-.93+0*x,.72+0*x],1)
            length,spacing={'lion':(4.45,.68),'wolf':(3.24,.57),
                            'tiger':(2.87,.52),'leopard':(1.85,.44)}[name]
    elif name=='zebra':
        ok=(y>44)&(side<1.1)
        aim=np.stack([x*.12,.88+0*x,.7+0*x],1)
        length,spacing=1.13,.23
    elif name=='cow':
        ok=(y>47.7)&(z<-2)&(side<2.2)&(normals[:,1]>-.2)
        aim=np.stack([.42-x*.07,-1+0*x,-.46+0*x],1)
        length,spacing=1.26,.18
    elif name=='ogre':
        ok=(y>58)&(y<67)&(z<-4)
        aim=np.stack([x*.026,-1+0*x,.24+0*x],1)
        length,spacing=3.2,.47
    elif name=='sheep':
        ok=(y>27)&(y<48)&(side<13)&(normals[:,1]>-.55)
        aim=np.stack([x*.06,-1+0*x,.50+0*x],1)
        length,spacing=1.58,.49
    else:
        raise ValueError(name)
    return ok,aim,length,spacing


def sample(mesh,name,part,rng,file,stem):
    v=mesh['positions']
    n=mesh['normals']
    faces=mesh['indices'].reshape(-1,3)
    triangles=v[faces]
    area=np.linalg.norm(np.cross(triangles[:,1]-triangles[:,0],triangles[:,2]-triangles[:,0]),axis=1)*.5
    pivot=triangles.mean(1)
    normal=unit(n[faces].mean(1))
    allowed,aim,L,spacing=design(name,part,pivot,normal)
    allowed &= area>.0001
    tex=mesh['uvs'][faces]
    if name=='zebra':
        allowed &= (tex[:,:,1].min(1)>.875)&(tex[:,:,0].min(1)>.25)&(tex[:,:,0].max(1)<.375)
    elif name!='cow':
        allowed &= tex[:,:,1].max(1)<.874
    if name not in ('bear','polar_bear'):
        import cv2
        rough=cv2.imread(str(file.parent/(stem+'_roughness.png')),0)
        avg=cv2.resize(rough,(512,512),interpolation=cv2.INTER_AREA)
        uv=np.minimum(511,(mesh['uvs'][faces].mean(1)*512).astype(int))
        cutoff={'ogre':142,'sheep':201,'ape':174,'chimp':174,'mandrill':170,'gorilla':174}.get(name,122)
        if name=='ogre':
            rgb=cv2.resize(cv2.imread(str(file.parent/(stem+'_albedo_1k.png'))),(512,512))
            b,g,r=rgb[uv[:,1],uv[:,0]].astype(float).T
            allowed &= (r>1.4*g)&(r>1.6*b)&(uv[:,0]<310)&(uv[:,1]>175)&(uv[:,1]<295)
        allowed &= avg[uv[:,1],uv[:,0]]>=cutoff
    prob=area*allowed
    assert prob.sum()>0,name
    ids=rng.choice(len(faces),size=int(prob.sum()*6/spacing**2),p=prob/prob.sum())
    bary=rng.dirichlet([1.4]*3,len(ids))
    roots=(triangles[ids]*bary[:,:,None]).sum(1)
    tree=cKDTree(roots)
    free=np.ones(len(ids),bool)
    keep=[]
    for i,root in enumerate(roots):
        if free[i]:
            keep.append(i)
            free[tree.query_ball_point(root,spacing)]=False
        if len(keep)>=min(1850,(65000-len(v))//20):
            break
    f=faces[ids[keep]]
    return f,bary[keep],aim[ids[keep]],L


def build(p,row,out):
    mesh=sf.read(str(p))
    side=p.with_suffix('.bwsm')
    targets=sf.read_morphs(str(side))
    name=row['species']
    part=int(row['stem'][-1])
    rng=np.random.default_rng(531+part)
    f,w,aim,L=sample(mesh,name,part,rng,p,row['stem'])
    count=len(f)
    def mean(values):
        return (values[f]*w[:,:,None]).sum(1)
    origins=mean(mesh['positions'])
    n=unit(mean(mesh['normals']))
    aim=unit(aim+rng.normal(size=aim.shape)*.14)
    across=unit(np.cross(n,aim))
    along=unit(np.cross(across,n))
    size=rng.uniform(.60,1.15,(count,1))*L
    if name in ('ape','gorilla','chimp','mandrill'):
        if part==1:
            size*=np.clip((origins[:,1:2]-28)*.185,.21,1)*np.clip((23-abs(origins[:,0:1]))*.27,.23,1)
    elif name in ('lion','wolf','tiger','leopard'):
        if part==0:
            shoulder=origins[:,1:2]+.28*abs(origins[:,0:1])
            size*=np.clip((shoulder-55)*.064,.19,1)
            size*=.71 if name!='lion' else .82
        else:
            size*=np.clip((origins[:,2:3]+23)*.18,.34,1)
            size*=np.clip((82-origins[:,1:2])*.23,.3,1)
            if name=='leopard':
                size*=.68
    elif name=='ogre':
        size*=np.clip((68-origins[:,1:2])*.28,.28,1)
    elif name=='sheep':
        size*=np.clip((origins[:,1:2]-26)*.21,.28,1)
    elif name in ("cow","zebra"):
        size*=rng.uniform(.68,1.23,(count,1))
    elif part==1:
        size*=np.where(origins[:,1:2]>48,.49,1)
        # Short underfur where the head rotates across the neck.
        bib=np.clip((origins[:,1:2]-40)*.24,0,1)*np.clip((.8-origins[:,2:3])*.40,0,1)
        size*=1-.39*bib
        chest=origins[:,1:2]-.35*abs(origins[:,0:1])
        size*=np.clip((chest-36.7)*.172,.09,1)
        size*=np.clip((origins[:,2:3]+8.5)*.36,.27,1)
    else:
        radius_x=abs(origins[:,0:1])
        size*=np.clip((18.2-radius_x)*.29,.22,1)*np.clip((origins[:,1:2]-35.4)*.26,.28,1)
    bend=rng.uniform(-.12,.12,(count,1))
    uv0=mean(mesh['uvs'])
    points=mesh['positions'][f]
    jac=np.linalg.pinv(points[:,1:]-points[:,:1],rcond=.001)@(mesh['uvs'][f][:,1:]-mesh['uvs'][f][:,:1])
    # Three elliptical sections, deeply embedded root, rounded crest and fine tip.
    offsets=[]
    normals=[]
    def vertex(t,width,height,cs,sn):
        if name=='sheep':
            # Short, rounded fleece clumps.
            width*=2.38 if t<.5 else 3.10
            height*=1.25
            if t>.9:
                height=-.08
            t*=.70
        elif name in ('bear','polar_bear'):
            # Round the end and turn it into the supporting volume.
            if t>.90:
                t=.815
                height=-.06
            elif t>.5:
                width*=1.21
                height*=.62
                t=.655
            else:
                width*=1.06
        elif name=='zebra':
            width*=.85
            t*=.88
        elif name!='ogre':
            width*=1.12
            height*=.87 if t>0 else 1
            if t>.9:
                t=.94
        offset=size*(along*t+n*height+across*(width+bend*t*t))
        offsets.append(offset)
        normals.append(unit(n*(.72+.31*sn)+across*(cs*.34)+along*(t-.4)*.26))
    for t,rise,radius,depth in [(-.16,-.085,.075,.044),(.32,.014,.124,.064),(.72,.062,.072,.039)]:
        for a in np.arange(6)*np.pi/3:
            vertex(t,np.cos(a)*radius,rise+np.sin(a)*depth,np.cos(a),np.sin(a))
    vertex(1,.0,.062,0,0)
    vertex(-.19,0,-.108,0,0)
    delta=np.stack(offsets,1)
    if name not in ('zebra','ogre'):
        # Bend tufts back towards the rounded skin to avoid isolated tip shadows.
        tree=cKDTree(mesh['positions'])
        for start,end in [(6,12),(12,18),(18,19)]:
            probe=delta[:,start:end].mean(1)
            _,near=tree.query(origins+probe,k=5)
            q=mesh['positions'][near]-origins[:,None]
            qn=mesh['normals'][near]
            valid=(qn*n[:,None]).sum(2)>.64
            plane=((q-probe[:,None])*qn).sum(2)
            adjust=(plane*valid).sum(1)/np.maximum(valid.sum(1),1)
            target=(.004 if start==6 else .023 if start==12 else -.009)*size[:,0]
            if name in ('bear','polar_bear'):
                target=(.0 if start==6 else .010 if start==12 else -.067)*size[:,0]
            if name=='sheep':
                target=(-.03 if start==6 else -.014 if start==12 else -.082)*size[:,0]
            correction=np.clip(adjust+target,-size[:,0]*.26,size[:,0]*.012)
            delta[:,start:end]+=(n*correction[:,None])[:,None]
    pos=origins[:,None]+delta
    norm=np.stack(normals,1)
    limit=.014 if name in ('tiger','lion','leopard','wolf','mandrill') else .021
    uv=uv0[:,None]+np.clip(delta@jac*.82,-limit,limit)
    uv=np.clip(uv,.0005,.9995)
    if name=='zebra':
        uv[:,:,0]=np.clip(uv[:,:,0],.253,.372)
        uv[:,:,1]=np.clip(uv[:,:,1],.878,.996)
    faces=[]
    for j in range(6):
        k=(j+1)%6
        for r in (0,6):
            faces.extend([(r+j,r+k,r+j+6),(r+k,r+k+6,r+j+6)])
        faces.extend([(12+j,12+k,18),(k,j,19)])
    # across x normal points along. Outward winding follows the parent.
    new_ids=np.array(faces)[None]+np.arange(count)[:,None,None]*20+len(mesh['positions'])
    influences=np.zeros((count,len(mesh['inv_bind'])))
    for s in range(3):
        np.add.at(influences,(np.arange(count)[:,None],mesh['bone_ids'][f[:,s]]),mesh['weights'][f[:,s]]*w[:,s,None])
    bones=np.argsort(-influences,axis=1)[:,:4]
    wt=np.take_along_axis(influences,bones,axis=1)
    wt/=wt.sum(1,keepdims=True)
    def extend(a,b):
        return np.concatenate([a,b.reshape(-1,a.shape[1])])
    def repeat(a):
        return np.repeat(a,20,axis=0)
    args={k:mesh[k] for k in ('original_model','submesh','primitive','original_texture_key','albedo','normal','roughness','inv_bind','flags')}
    args.update(positions=extend(mesh['positions'],pos),normals=extend(mesh['normals'],norm),
                uvs=extend(mesh['uvs'],uv),indices=np.r_[mesh['indices'],new_ids.flatten()],
                weights=extend(mesh['weights'],repeat(wt)),bone_ids=extend(mesh['bone_ids'],repeat(bones)))
    assert len(args['positions'])<65536 and np.isfinite(pos).all()
    out.mkdir(exist_ok=True,parents=True)
    sf.write(str(out/p.name),**args)
    morphs={}
    for key,target in targets.items():
        # Transport each lock with its root normal at all six morph extremes.
        dn=mean(target['dN'])
        nn=unit(n+dn)
        axis=np.cross(n,nn)[:,None,:]
        c=np.sum(n*nn,axis=1)[:,None,None]
        def rotated(v):
            return np.cross(axis,v)+np.cross(axis,np.cross(axis,v))/np.maximum(1+c,.15)
        morphs[key]=(extend(target['dP'],mean(target['dP'])[:,None,:]+rotated(delta)),
                     extend(target['dN'],rotated(norm)))
    sf.write_morphs(str(out/side.name),morphs,{k:v['axis'] for k,v in targets.items()},
                    {k:v['albedo'] for k,v in targets.items()})
    return count


def recup(m):
    p=m['positions'].copy()
    ids=m['bone_ids'].copy()
    wt=m['weights'].copy()
    moved=np.zeros(len(p),bool)
    for bone,sign in ((14,1),(15,-1)):
        ear=(wt*(ids==bone)).sum(1)
        influence=np.clip((ear-.07)/.85,0,1)
        influence=influence*influence*(3-2*influence)
        outward=np.clip((sign*p[:,0]-3.05)/3.55,0,1)
        droop=np.clip((46.3-p[:,1])/3.4,0,1)
        p[:,0]-=sign*influence*outward*.92
        p[:,1]+=influence*(droop*.89-.16)
        p[:,2]+=influence*(-.55-.25*np.sin(np.pi*droop))
        for i in np.flatnonzero(influence>0):
            j=np.flatnonzero((ids[i]==bone)&(wt[i]>0))[0]
            head=np.flatnonzero(ids[i]==12)
            h=head[0] if len(head) else np.flatnonzero(wt[i]==0)[0]
            ids[i,h]=12
            transfer=.72*wt[i,j]
            wt[i,h]+=transfer
            wt[i,j]-=transfer
            moved[i]=True
    tri=m['indices'].reshape(-1,3)
    def normals(x):
        f=x[tri]
        surface=np.cross(f[:,1]-f[:,0],f[:,2]-f[:,0])
        out=np.zeros_like(x)
        for k in range(3):
            np.add.at(out,tri[:,k],surface)
        return unit(out)
    n=m['normals'].copy()
    n[moved]=unit(n+normals(p)-normals(m['positions']))[moved]
    m.update(positions=p,bone_ids=ids,weights=wt,normals=n)
    print('Ear vertices',int(moved.sum()))
    return moved
