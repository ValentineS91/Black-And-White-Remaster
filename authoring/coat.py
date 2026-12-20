import struct
import cv2 as cv
import numpy as np

MAGIC = b"BWSK"
VERSION = 1
HEADER = struct.Struct("<4sIIIII64sIIQ64s64s64s6f")      # 320 bytes


def read(path):
    with open(path, "rb") as stream:
        b = stream.read()
    h = HEADER.unpack_from(b, 0)
    if h[0] != MAGIC or h[1] != VERSION:
        raise ValueError("not a BWSK v1 file")
    V, I, NB, flags = h[2], h[3], h[4], h[5]
    z = lambda x: x.split(b"\0")[0].decode("ascii")
    out = {"version": h[1], "flags": flags, "original_model": z(h[6]), "submesh": h[7], "primitive": h[8],
           "original_texture_key": "%016X" % h[9], "albedo": z(h[10]), "normal": z(h[11]), "roughness": z(h[12]),
           "bbox": (np.array(h[13:16]), np.array(h[16:19]))}
    o = HEADER.size
    for name, dt, shape in (("inv_bind", "<f4", (NB, 4, 4)), ("positions", "<f4", (V, 3)), ("normals", "<f4", (V, 3)),
                            ("uvs", "<f4", (V, 2)), ("bone_ids", "u1", (V, 4)), ("weights", "<f4", (V, 4)), ("indices", "<u4", (I,))):
        n = int(np.prod(shape)) * np.dtype(dt).itemsize
        out[name] = np.frombuffer(b, dt, int(np.prod(shape)), o).reshape(shape)
        o += n
    if o != len(b):
        raise ValueError(f"size mismatch: {o} != {len(b)}")
    return out


# length at 1k, tuft radius, colour contrast, relief, coat highlight shift,
# fine normal retention, minimum neutral roughness, mask saturation point
PROFILE = {
    'bear':       (19, 2.4, .087,.065,-.025,.76,.51,.69),
    'polar_bear': (22, 2.9, .061,.067, .026,.75,.44,.57),
    'chimp':      (13, 1.7, .084,.054,-.072,.96,.63,.76),
    'gorilla':    (19, 2.5, .093,.058,-.078,.93,.62,.76),
    'ape':        (12, 1.8, .064,.046,-.048,.96,.65,.76),
    'mandrill':   (15, 1.8, .063,.053,-.044,.95,.64,.74),
    'lion':       (24, 2.4, .086,.075,-.028,.90,.47,.65),
    'wolf':       (17, 2.0, .065,.061,-.016,.92,.47,.63),
    'tiger':      (10, 1.5, .043,.045,-.013,.97,.48,.65),
    'leopard':    (8, 1.3, .037,.041,-.019,.97,.47,.66),
    'cow':        (8, 1.2, .049,.044,-.032,.92,.45,.68),
    'horse':      (11, 1.6, .058,.045,-.039,.92,.46,.62),
    'zebra':      (8, 1.3, .028,.037,-.025,.90,.48,.62),
    'sheep':      (6, 2.3, .078,.071, .020,.90,.55,.79),
    'rhino':      (4, 1.3, .049,.068, .011,.98,.40,.64),
    'tortoise':   (5, 1.6, .043,.052, .006,.98,.35,.54),
    'ogre':       (16, 1.7, .085,.065,-.062,.93,.66,.77),
}


def smooth(x,lo,hi):
    z=np.clip((x-lo)/(hi-lo),0,1)
    return z*z*(3-2*z)


def blur(x,r):
    return cv.GaussianBlur(x,(0,0),r)


def down(x):
    return cv.resize(x,(1024,1024),interpolation=cv.INTER_AREA)


def normalise(a):
    return np.clip((a-a.mean())/max(.00001,a.std()),-2.6,2.6)


def groom(n,length,width,rng):
    # The local principal axis of the fine normal variation is across the hair.
    # Work modulo pi, then carry the sign along each streamline at every step.
    x,y=[(n[:,:,i].astype(np.float32)-127.5)*(1 if i==0 else -1) for i in (0,1)]
    x-=blur(x,2)
    y-=blur(y,2)
    a,b=blur(down(x*x-y*y),4),blur(down(2*x*y),4)
    theta=.5*np.arctan2(b,a)+np.pi*.5
    direction=np.stack([np.cos(theta),np.sin(theta)],axis=2)
    yy,xx=np.indices((1024,1024),dtype=np.float32)
    field=blur(rng.standard_normal(xx.shape,dtype=np.float32),width)
    strand=blur(rng.standard_normal(xx.shape,dtype=np.float32),.75)
    acc=field.copy()
    tip=strand.copy()
    for sign in (-1,1):
        u,v=xx.copy(),yy.copy()
        dx,dy=direction[:,:,0]*sign,direction[:,:,1]*sign
        for step in range(1,length+1):
            u+=dx
            v+=dy
            def sample(src):
                return cv.remap(src,u,v,cv.INTER_LINEAR,borderMode=cv.BORDER_REFLECT)
            acc+=sample(field)*(1-step/(length+1))
            if step<=length//2:
                tip+=sample(strand)
            d=sample(direction)
            orient=np.where(dx*d[:,:,0]+dy*d[:,:,1]<0,-1,1).astype(np.float32)
            dx,dy=orient*d[:,:,0],orient*d[:,:,1]
    return normalise(acc),normalise(tip)


def fields(species,p,base,mesh,seed):
    length,width,contrast,relief,shift,keep,low,high=PROFILE[species]
    rng=np.random.default_rng(seed)
    part=int(p.stem[-1])
    r=blur(down(base[2][:,:,0].astype(np.float32)/255),3)
    y=down(cv.cvtColor(base[0],cv.COLOR_RGB2GRAY).astype(np.float32)/255)
    uv=np.rint(mesh['uvs']*1024-.5).astype(np.int32)
    coverage=np.zeros(r.shape,np.uint8)
    for tri in uv[mesh['indices'].reshape(-1,3)]:
        cv.fillConvexPoly(coverage,tri,1)
    edge=smooth(cv.distanceTransform(coverage,cv.DIST_L2,5),0,4)
    mask=smooth(r,low,high)*edge
    # Restrict fur to the painted body. The strip holds sculpted features.
    if species!='cow':
        mask[895:]=0
    if species in ('rhino','tortoise'):
        # Follow the existing plate ridges and scute grooves.
        ridge=np.clip((blur(y,1.2)-blur(y,6))*11,-1.9,1.9)
        grain=normalise(blur(rng.standard_normal(y.shape,dtype=np.float32),width))
        tufts=.84*ridge+.21*grain
        detail=.67*ridge+.33*grain
    else:
        clumps,fibres=groom(base[1],length,width,rng)
        tufts=.79*clumps+.32*fibres
        detail=.65*clumps+.35*fibres
        if species=='sheep':
            # Curled fleece clusters. Keep the hair of the face short.
            flock=normalise(blur(rng.standard_normal(y.shape,dtype=np.float32),3.3))
            curls=normalise(-abs(flock))
            wool=smooth(r,.735,.845)
            tufts=tufts*(1-.68*wool)+wool*(.48*curls+.30*flock)
            detail=detail*(1-.74*wool)+wool*.8*curls
            mask*=.48+.52*wool
        if species in ('bear','polar_bear') and part==1:
            # Temper the soft muzzle, retain the stronger ruff on both sides.
            mask*=1-.59*smooth(blur(y,6),.32 if species=='bear' else .87,.61 if species=='bear' else .98)
        if species in ('tiger','leopard','zebra'):
            # Keep graphic markings clean.
            mask*=1-.68*smooth(abs(y-blur(y,3)),.035,.16)
        if species=='lion':
            mask*=.58+.42*(1-smooth(blur(y,3),.14,.48))
        if species=='wolf':
            mask*=.72+.28*smooth(blur(y,3),.30,.70)
    pigment=mask*tufts*contrast
    # Remove any broad value change. Separate the highlighted tips and roots.
    pigment-=blur(pigment,16)*mask
    rough=mask*(shift-.034*tufts)
    if species in ('ape','chimp','gorilla','mandrill','ogre'):
        skin=edge*smooth(r,.43,.55)*(1-smooth(r,.62,.70))
        rough+=skin*(.025+.022*np.clip((blur(y,4)-y)*8,-1,1))
        if species=='ogre':
            pigment+=skin*np.clip((y-blur(y,5))*.29,-.045,.045)
    if species in ('cow','horse','zebra','sheep','rhino'):
        # Subtle surface break on keratin and hide, keeping dark wet nostrils.
        keratin=edge*smooth(r,.23,.31)*(1-smooth(r,.38,.49))*smooth(blur(y,2),.20,.57)
        rough+=keratin*(.060+.026*np.clip((blur(y,4)-y)*8,-1,1))
    dx=cv.Sobel(detail,cv.CV_32F,1,0,scale=.125)
    dy=cv.Sobel(detail,cv.CV_32F,0,1,scale=.125)
    gain=relief/max(.07,np.sqrt((dx*dx+dy*dy).mean()))
    return np.stack((pigment,rough,(keep-1)*mask,
                     -mask*dx*gain,mask*dy*gain),axis=2)


def apply(src,fields):
    a,n,r=src
    # Evaluate in strips to keep full-resolution working memory bounded.
    fs=[cv.resize(fields[:,:,j],(4096,4096),interpolation=cv.INTER_CUBIC) for j in range(5)]
    for i in range(0,4096,256):
        sl=slice(i,i+256)
        pigment,rough,retain,dx,dy=[x[sl] for x in fs]
        colour=a[sl].astype(np.float32)
        gain=1+pigment[:,:,None]
        # Avoid clipping the light fur to white.
        a[sl]=np.clip(colour*gain+.5,0,255)
        r[sl]=np.clip(r[sl].astype(np.float32)+255*rough[:,:,None]+.5,0,255)
        v=n[sl].astype(np.float32)/127.5-1
        v[:,:,0]=v[:,:,0]*(1+retain)+dx
        v[:,:,1]=v[:,:,1]*(1+retain)+dy
        v/=np.maximum(.01,np.linalg.norm(v,axis=2,keepdims=True))
        n[sl]=np.clip(v*127.5+128,0,255)
    return src
