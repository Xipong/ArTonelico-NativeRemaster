"""Dawn at Sol Ciel. Paint the Windows launcher cover at 3x into AGENT_OUT_DIR.

This is a cropped, illustrative side view: the upper mast continues off the page.
All geometry is drawn here. References consulted, not sampled:
- First_Tower.jpg, First_tower_2.jpg: profiles of the upper and lower sections.
- Creative Uncut, Melody of Elemia gallery: settlement and terrain studies.
- EXA_PICO ARM_Backup/Settei_book_translations/World_section: Frozen Eye and
  the junctions of the Musical Corridor after the sixth board fell.
Art direction references: https://exapico.wiki.gg/wiki/First_Tower_of_Ar_tonelico
and https://exapico.wiki.gg/wiki/Wings_of_Horus (Third Era).
"""
from pathlib import Path
from math import cos, sin, pi, sqrt, radians
import os
import random

import numpy as np
from PIL import Image, ImageDraw

out = Path(os.environ['AGENT_OUT_DIR'])
S = 3
W, H = 1120*S, 558*S
X = 790
rng = np.random.default_rng(349)
random.seed(209)
R, pick = random.uniform, random.choice
y, x = np.ogrid[:H, :W]
x, y = x.astype('f')/S, y.astype('f')/S


def rgb(code):
    return np.array(list(bytes.fromhex(code)), dtype='f')


def mix(a, b, t):
    return a + (b-a)*t.clip(0,1)[...,None]


def texture(w, h=0):
    low = rng.standard_normal((int(558/(h or w))+2, int(1120/w)+2), dtype='f')
    return np.array(Image.fromarray(low).resize((W,H), Image.Resampling.BICUBIC))


def fbm(w, h, levels=6):
    return sum(texture(w/2**k, h/2**k)*.55**k for k in range(levels))


def canvas(z):
    global im, d
    im = Image.fromarray(z.clip(0,255).astype('uint8'))
    d = ImageDraw.Draw(im, 'RGBA')


def pts(points):
    return [(round(a*S),round(b*S)) for a,b in points]


def line(points, color, width=.42):
    d.line(pts(points), '#'+color, max(1, round(width*S)), joint='curve')


def poly(points, color, edge=None, width=.45):
    d.polygon(pts(points), '#'+color)
    if edge:
        line(points+[points[0]], edge, width)


def disk(a,b,w,h,c):
    d.ellipse(pts([(a-w,b-h),(a+w,b+h)]),'#'+c)


def rect(a,b,w,h,c):
    d.rectangle(pts([(a,b),(a+w,b+h)]),'#'+c)


def arc(a,b,w,h,u=0,v=360,angle=0):
    rot = radians(angle)
    return [(a+w*cos(t)*cos(rot)-h*sin(t)*sin(rot), b+w*cos(t)*sin(rot)+h*sin(t)*cos(rot))
            for t in (radians(u+(v-u)*i/116) for i in range(117))]


def curve(points,n=90):
    a,b,c,d = np.asarray(points,dtype='f')
    t = np.linspace(0,1,n)[:,None]
    return a*(1-t)**3 + b*3*t*(1-t)**2 + c*3*t*t*(1-t) + d*t**3


# Daybreak. Thin cirrus streaks and a long shaft of light behind the horn.
wind = fbm(84,13)
light = np.hypot((x-936)*.60, (y-351)*.87)
z = mix(rgb('071431'),rgb('144D94'),(y+78)/365+x/1700)
z = mix(z,rgb('2B9FD6'),(495-light+wind*3)/320)
z = mix(z,rgb('8BE3F3'),(316-light+wind*2)/242)
z = mix(z,rgb('FFF6CF'),(175-light)/140)
z += np.clip(wind-1.08,0,2)[...,None]*10
z += (np.sin(x/69 + y/38)*1.8)[...,None]
canvas(z)
del z
for _ in range(880):
    a,b=R(0,1120),R(0,284)
    if b<150 or a>470:
        disk(a,b,R(.2,.8),R(.25,.68),pick(['F1FCFF80','FFDE9B6A','FFFFFF97','A7EEFF4A']))
for a,b in [(67,144),(446,90),(612,34),(695,141),(1068,161),(532,189),(350,54)]:
    disk(a,b,1.1,1.1,'FFF9DF')
    line([(a-3,b),(a+3,b)],'FBFFE4A8')
    line([(a,b-5),(a,b+5)],'FFE4AEAC')
for i in range(41):
    a,b=R(470,1160),R(10,259)
    w=R(18,158)
    line([(a-w,b+w*.31),(a,b)],pick(['FFFFFF25','A4F5FF36','FFFCDE33']),R(.24,.86))


def clouds(banks,scale,opacity=1,near=False):
    # Irregular lobes, eroded by several scales of noise. Shade the caps from upper right.
    dist = np.full((H,W),-180,dtype='f')
    for a,b,w,h in banks:
        for j in range(21):
            size = R(.08,.51) if j else 1
            u = R(-.98,.98) if j else 0
            v = R(-1.06,-.49)*sqrt(1-u*u) if j else 0
            k, t = a+u*w, b+v*h
            r, q = w*size,h*size*R(.7,1.14) if j else h
            ix,ex = max(0,int((k-r-54)*S)),min(W,int((k+r+54)*S))
            iy,ey = max(0,int((t-q-54)*S)),min(H,int((t+q+54)*S))
            if ix>=ex or iy>=ey:
                continue
            layer = dist[iy:ey,ix:ex]
            np.maximum(layer, (1-np.hypot((x[:,ix:ex]-k)/r,(y[iy:ey]-t)/q))*q, out=layer)
    fuzz = fbm(24*scale,16*scale,7)
    dist += fuzz*4.3*scale
    height = dist/scale
    depth = height[(np.arange(H)-9*S).clip(0,H-1),:][:,(np.arange(W)+7*S).clip(0,W-1)]
    shade = (height*.56 + depth*.44 + 2.4*fuzz)
    side = (1-abs(x-913)/570).clip(0,1)
    c = mix(rgb('FFFEDA'),rgb('FFEDD2'),shade/8)
    c = mix(c,rgb('BBD9E6' if not near else 'A4C1D3'),(shade-7)/14)
    c = mix(c,rgb('6CA0CC' if not near else '496A97'),(shade-18)/20)
    c = mix(c,rgb('4B78AB' if not near else '2F416D'),(shade-40)/30)
    c += (5*fuzz)[...,None]
    c += (side*15)[...,None]
    canvas(mix(np.asarray(im,dtype='f'), c, ((height+1.4)*.33).clip(0,1)*opacity))


clouds([(1129,266,141,100),(943,352,157,63),(768,379,250,42),(556,410,159,38),
        (350,465,126,37),(50,480,214,78)],.78,.93)
clouds([(1165,388,137,142),(1024,432,192,64),(765,494,195,75),(514,512,136,70),
        (400,487,140,41),(123,487,190,49),(-65,410,133,77)],1)
# Crepuscular rays. Converge above and to the right of the frame.
z = np.array(im,dtype='f')
w = (x-1250)/(y+136)
z += (np.maximum(0,np.sin(27*w)+.80*np.sin(61*w)+.64*np.sin(77*w)-.58)*13*((x-345)/460).clip(0,1))[...,None]
z += (np.exp(-np.hypot((x-952),y-286)/110)*71)[...,None]
canvas(z)
del z, w

# Mineral palette, with thin warm edges on the lit side of the architecture.
ink, steel, cold, shadow = '18223E','526079','A3B1BE','2B3650'
brass, glow, sun, bronze = 'DA9237','FFE28E','FFFBDC','88472B'
cream, stone, aqua = 'FAE3AE','B99667','6BF5F0'
# Study metal as bands of reflected sky, shadow and light. The incidence along
# curved surfaces changes with each bevel. Stops are linear in image coordinates.
alloys = {
    'navy': '314064 1C294A 152341 162742 253B5B 3C5572 607995 96ADC0 B6D3DD 6D88A4 344263',
    'bronze': '4D3741 533037 803E28 A55725 B77734 DA9D4F FAD185 FFE89A F9B155 A2592F 60373A',
    'ice': '384983 394387 576EAB 708FC1 83BCED B4DDFF E5FBFF F9FFFF B8CFED 6678A8 3D436B',
    'gold': '66422F 985516 A77621 CD9420 DEB22F FFDE5C FFF9B1 FFFFE6 F9DF70 C6A13E 80531D',
    'pearl': '464D59 545962 79756B A29C83 BAB196 DBD8C4 F5F5DF FFFFF5 E9DCB9 989379 55576A',
    'stone': '343349 493B43 755049 865949 AE7152 D98F54 ECA573 F6C085 FFD794 D79365 78504D',
    'blue': '193056 1D355E 1B3569 284777 365BB1 5287D6 68CCFB B3ECFF 74B6E9 294485 2B376A',
}
ramps={key:np.stack([rgb(v) for v in values.split()]) for key,values in alloys.items()}


def patch_rgb(x0,y0,mask,colors):
    pixels = Image.fromarray(colors.clip(0,255).astype('uint8'))
    im.paste(pixels, (x0,y0), Image.fromarray(mask.astype('uint8')*255))


def surface(key,t):
    ramp = ramps[key]
    u = t.clip(0,.9999)*(len(ramp)-1)
    i = u.astype('int32')
    return mix(ramp[i],ramp[i+1],u-i)


def turned(a, b, profile, key='pearl', facets=0, flutes=0, shadow_top=.24):
    """Shade a revolved cross-section. Pairs are (drop from b, radius)."""
    v,r = np.array(profile).T
    radius = max(r)
    x0,x1 = int((a-radius-1)*S),int((a+radius+1)*S)
    y0,y1 = int((b+min(v)-1)*S),int((b+max(v)+1)*S)
    yy,xx=np.ogrid[y0:y1,x0:x1]
    dx = (xx+.5)/S-a
    dy = (yy+.5)/S-b
    # The horizon is near the resonators. High rims are seen from underneath.
    skew = min(.15,max(-.14,(b-258)*.00057))
    offset = dy - skew * np.sqrt(np.maximum(0,np.interp(dy,v,r)**2-dx**2))
    width = np.interp(offset,v,r)
    mask = (np.abs(dx)<=width) & (offset>=min(v)) & (offset<=max(v))
    angle = np.arcsin((dx/np.maximum(width,.01)).clip(-1,1))
    bevel = np.arctan(np.interp(offset,v,np.gradient(r,v)))
    normal = angle
    if facets:
        normal = np.round(angle*facets/(2*pi))*(2*pi/facets)
    if flutes:
        normal = normal+.09*np.sin(angle*flutes)
    c = surface(key,(np.sin(normal)+1)*.5)
    diffuse = .92+.16*np.sin(bevel)-.13*abs(np.sin(bevel))
    diffuse -= shadow_top*np.exp(-(offset-min(v)).clip(0,100)/max(1.2,radius*.14))
    spec = np.exp(-((normal-.42+bevel*.25)/.105)**2)*.48 + np.exp(-((normal+1.01)/.13)**2)*.12
    spec += .48*np.exp(-((bevel-.77)/.19)**2)*(.6+.4*np.sin(normal))
    if key=='stone':
        spec*=.21
        u = offset/2.3
        step = angle*radius*.19+(np.floor(u)%2)*.46
        diffuse -= .16*((u%1<.095)|(step%1<.035))
    diffuse += rng.standard_normal(mask.shape)*.035
    c = c*diffuse[...,None]+spec[...,None]*rgb('FFF6C5')
    c += np.exp(-((angle-1.42)/.17)**2)[...,None]*rgb('F5D79A')
    c += np.exp(-((angle+1.42)/.15)**2)[...,None]*rgb('507AB1')
    patch_rgb(x0,y0,mask,c)


def column(a,b,r,h,key='navy',**opts):
    turned(a,b,[(0,r),(h,r)],key,**opts)


def mould(a,b,r,h,key='pearl',facets=14):
    turned(a,b,[(0,.89*r),(.12*h,r),(.24*h,r),(.31*h,.97*r),
                (.74*h,.97*r),(.8*h,r),(.92*h,.98*r),(h,.86*r)],key,facets)
    for t,col in [(0,ink),(.14,sun+'99'),(.8,ink+'A0'),(.91,stone)]:
        line(arc(a,b+h*t,r,r*(b-258)*.00056,0,180),col,.39)


def arcade(a,b,r,h,count,key='stone'):
    column(a,b,r,h,key,facets=count*3)
    for j in range(count):
        angle=(j+.5)*pi/count
        u=a-cos(angle)*r
        w=.34*pi*r/count*sin(angle)
        v=b+(b-258)*.00056*r*sin(angle)
        for k,color in [(1.26,'764739'),(1.15,'D69E69'),(.97,'202033'),(.7,'0E192C')]:
            disk(u,v+h*.45,w*k,h*k*.235,color)
            rect(u-w*k,v+h*.45,2*w*k,h*.43,color)
        for t in [-.42,.42]:
            line([(u+w*t,v+h*.49),(u+w*t,v+h*.84)],pick(['E1B66D','814836']),.5)
        line([(u-w,v+h*.68),(u+w,v+h*.68)],'DB935C')
        line([(u-w,v+h*.89),(u+w,v+h*.89)],cream,.6)
        line([(u+w*1.3,v+h*.4),(u+w*1.3,v+h*.89)],cream,.45)


def spire(a,b,w,h):
    turned(a,b-h,[(0,.1),(.48*h,w*.8),(.55*h,w),(.63*h,w*.78),(h,w)],'navy',8)
    line([(a,b-h),(a+w*.86,b-h*.53)],sun,.5)
    mould(a,b-h*.47,w*1.15,1.35,'bronze')
    for f in [.32,.23,.14]:
        disk(a+w*.22,b-h*f,.36,.78,glow)


# Platina: tiers of needle-like spires with suspensor frames and a fabric fin.
column(X,-2,7.9,112)
for v in [6,17,28,72]:
    mould(X,v,8.35,1.9,'navy')
for side in [-1,1]:
    path=[(X+side*7,10),(X+side*23,26),(X+side*24,53),(X+side*14,61)]
    for width,color in [(3.2,ink),(2.3,bronze),(1.2,brass),(.5,glow)]:
        line(path,color,width)
    for a,b in path[1:3]:
        disk(a,b,2.4,2.6,bronze)
        disk(a+.46,b-.3,1.2,1.45,glow)
for j in range(3):
    a=X+12+j*6
    b=19+j*3
    poly([(a,b),(a+7,b+2),(a+10,b+18),(a+6,b+15),(a+1,b+15)],['BDD6E9','FFFEF1','E0DEBD'][j],steel)
    line([(a,b-2),(a+1,b+18)],stone,.68)
mould(X,53,21,6,'bronze')
turned(X,58,[(0,20),(3,12),(6,9),(9,7)],'gold',18)
for i in [-1,1]:
    spire(X+14*i,53,3.8,29)
    spire(X+20*i,55,2.5,23)
    poly([(X+i*24,35),(X+i*28,50),(X+i*24,67),(X+i*22,49)],steel,ink)
    line([(X+i*24,35),(X+i*24,66)],glow,.7)
for i in range(-4,5):
    a=X+3.75*i
    h=R(11,21) if i else 30
    spire(a,55,2.1,h)
    column(a,49,1.98,7,'bronze')
    line([(a,51),(a,55)],glow,.7)
mould(X,55,17,2.8,'gold')
mould(X,68,9.3,3,'bronze')


def ice_spear(a,b,w,h,lean,cold=False):
    left,mid,right = ('36478D','628ACC','E3FFFF') if cold else ('7753A4','C38EEB','FFF6FC')
    def v(dx,t):
        return a+dx*w+t*lean,b-t*h
    ridge=[v(0,0),v(-.64,.39),v(-.47,.76),v(.65,1)]
    west=[v(0,0),v(-1.28,.39),v(-1.24,.74),v(.65,1)]
    east=[v(0,0),v(.31,.36),v(.40,.82),v(.65,1)]
    poly(west+east[::-1],left,ink,.55)
    for j in range(3):
        poly([ridge[j],east[j],east[j+1],ridge[j+1]],[mid,right,'FFFFFF'][j])
        poly([ridge[j],west[j+1],ridge[j+1]],[left,mid,right][j])
    line(ridge,'FFFFFF',.81)
    line(east,'FFF1F6',.55)
    line([west[1],ridge[2],east[1]],'FCF5FF',.38)
    line([west[1],east[1],east[2]],'E7ECFE',.42)
    if not cold:
        line([v(0,.15),v(-.46,.46),v(.24,.83)],'FFF6FC',.8)
        for t in [.36,.44,.55,.72]:
            disk(*v(-.42,t),.79,.9,'FFFFFF')


for off in [-12,-6,8,2,13,-2,5,-8]:
    ice_spear(X+off,115,4.2,R(25,41),R(-4,2),True)
mould(X,113,22,4,'pearl')
for i in [-1,1]:
    ice_spear(X+24*i,167,8.52*i,61,44*i)
    ice_spear(X+20*i,158,4.3*i,42,19*i)
for broad,color in [(5,bronze),(3.8,brass),(1.8,sun)]:
    line(arc(X,138,25,8,180,360,-26),color,broad)
for points,color in [([(0,-17),(-13,-3),(3,1)],'FFD75D'), ([(0,-17),(3,1),(13,-3)],'FFFDF8'),
                     ([(-13,-3),(3,1),(0,19)],'D5761D'), ([(13,-3),(3,1),(0,19)],'FFD32B')]:
    poly([(X+dx,138+dy) for dx,dy in points],color,sun,.65)
for width,color in [(4.6,bronze),(3.7,'CD881C'),(1.2,'FFF8AD')]:
    line(arc(X,138,25,8,0,180,-26),color,width)

# Scorched outer casing below the air gap. Keep the breach irregular, not a cut cylinder.
column(X,158,12,25,'navy',flutes=17)
mould(X,158,15,4,'pearl')
mould(X,171,13,3,'ice')
turned(X,174,[(0,11),(4,11),(9,15),(14,18.3),(18,19.5),(24,18),(43,18)],'navy')
for b,r in [(182,15.4),(188,18.4),(196,18.5),(212,18.5)]:
    line(arc(X,b,r,1,0,180),'122342',.95)
    line(arc(X,b+.68,r,1,0,180),'ADBBBC',.35)
poly([(X-19,191),(X-4,193),(X+3,202),(X+6,211),(X-8,219),(X-18,213),(X-14,206)],'0A1528')
for i in range(124):
    t=R(0,1)
    a=X-12+R(-6,8)+sin(t*3)*6
    b=193+t*23+R(-2,1)
    if i%3==0:
        a-=R(10,45)*(.33+t*.94)
        b+=R(-14,14)
    r=R(.42,2.7)*(1 if a>X-23 else .48)
    disk(a,b,r,r*.79,pick(['0A1529','10152B','202F4A','30334E']))
    line([(a-.46*r,b-r*.7),(a+r*.55,b-r*.48),(a+r*.89,b)],pick([cold,steel,stone]),.42)
for v,k in [(215,'navy'),(223,'navy'),(231,'pearl')]:
    mould(X,v,20,8,k,10)


# The Musical Corridor: six remaining Resonance Boards plus the central hub.
for side in [-1,1]:
    for index,(length,goal) in enumerate([(113,245-6*side),(71,244-2*side),(92,258-3*side)]):
        path=curve([(X+side*7,250),(X+side*54,238+index*6),(X+side*67,goal),(X+side*length,goal+2)])
        line(path,'2C3750',1.45)
        line(path,cream,.52)
for off in [-12,0,12]:
    turned(X+off,237,[(0,5),(5,4),(7,4.7),(19,4.2),(21,5.6),(24,5.4)],'pearl',flutes=9)
    for v in [239,244,253,257]:
        mould(X+off,v,5,1.8,'bronze' if v==244 else 'pearl')


def timpano(a,b,r,depth):
    for radius,shift,key in [(.84,depth*.53,'bronze'),(.97,depth*.2,'navy'),(1,0,'pearl')]:
        turned(a,b+shift,[(0,r*radius*.8),(.65,r*radius),(depth*.42,r*radius),(depth*.67,r*radius*.9)],key,18)
    for k,color in [(1,ink),(.987,sun),(.94,'B1B6BE'),(.82,'E7DEBA'),(.66,stone),(.61,cream),(.31,steel)]:
        disk(a,b,r*k,r*.106*k,color)
    for j in range(13):
        t=j*pi/12
        u,v=a+r*.93*cos(t),b+r*.106*sin(t)
        line([(u,v),(u,v+depth*.46)],ink,.65)
        disk(u+.35,v+1,.45,.5,sun)
    line(arc(a,b+depth*.51,r*.97,r*.079,10,162),bronze,.6)
    line(arc(a,b+depth*.6,r*.97,r*.079,10,162),glow,.44)
    disk(a,b,r*.17,r*.024,sun)
    for i in [-1,1]:
        u=a+i*r*.71
        line([(u-3,b+1),(u-2,b-1),(u+3,b-1),(u+4,b+1)],steel,.81)
    for index in range(7):
        t=index*pi/7+pi/14
        u,v=a+r*.89*cos(t),b+r*.115*sin(t)
        poly([(u-2,v),(u+2,v),(u+1.15,v+depth*.79),(u-1.15,v+depth*.79)],'354661')
        line([(u-1,v+.3),(u+1,v+.3)],sun,.5)
        disk(u,v+depth*.55,.66,.55,'7CD8DC')


for plate in [(-133,248,27,7),(-67,240,30,7),(60,242,28,6),(128,232,33,7),
              (-90,261,40,9),(97,256,40,9),(0,261,40,9)]:
    u,v,r,h=plate
    timpano(X+u,v,r,h)

# Pipes are swept along their centreline. Use the actual tangent for highlights
# and a darkened convex underside rather than uniformly coloured outlines.
def tube(points,r,key='gold',shaded=0,returns=False):
    path=np.array(points,dtype='f')
    tangent=np.gradient(path,axis=0)
    normals=np.stack([-tangent[:,1],tangent[:,0]],1)
    normals/=np.maximum(.001,np.linalg.norm(normals,axis=1)[:,None])
    if np.mean(normals[:,1])<0:
        normals=-normals
    if np.isscalar(r):
        r=np.full(len(path),r)
    offsets=normals*r[:,None]
    # Rasterize strips as quads with overlapping edges at the supersampled scale.
    a=np.linspace(1,-1,round(max(r)*S*2)+7)
    angle=np.arcsin(a[:,None])
    lighting=.77*normals[:,0]-.62*normals[:,1]
    half=lighting[None,:]*np.sin(angle)+.35*np.cos(angle)
    brightness=.65+.5*half+.19*(1-np.cos(angle))
    colors=surface(key,(.40+half*.53))
    t=np.linspace(0,1,len(path))[None,:]
    specular = .62*np.exp(-((half-.78)/.12)**2) + .29*np.exp(-((a[:,None]-.8)/.08)**2)
    specular += .58*np.exp(-((a[:,None]+.2-.34*np.sin(t*5))/.065)**2)
    shadow = (1-shaded*np.exp(-((t-.52)/.31)**2))
    if returns:
        shadow = shadow*(.54+.46*np.minimum(1,np.minimum(t,1-t)*9))
    rgb8=((colors*brightness[...,None]+specular[...,None]*rgb('FFF6B2'))*shadow[...,None]).clip(0,255).astype('uint8')
    for k in range(len(a)-1):
        edge=path+offsets*a[k]
        inner=path+offsets*a[k+1]
        for j in range(len(path)-1):
            c=tuple(int(v) for v in rgb8[k,j])
            d.polygon(pts([edge[j],edge[j+1],inner[j+1],inner[j]]),c)
    # Do not stroke the hidden cusp where the tube folds onto itself.
    if returns:
        inner_edge=path+offsets
        line(inner_edge[:24],ink,.5)
        line(inner_edge[56:],ink,.5)
    else:
        line(path+offsets,ink,.44)
    line(path-offsets,glow,.52)


def bell(a,b,angle,r,length):
    t=radians(angle)
    ax,ay=cos(t),sin(t)
    def lip(u,v):
        return (a+u*ax-v*ay,b+u*ay+v*ax)
    def flare(k,side):
        return lip((k-1)*length,side*r*(.195+.805*k**3.25))
    for j in range(140):
        k=j/70-1
        col=surface('gold',np.array(.48-.47*k))
        col=col*(.68+.21*cos(k*2)) + rgb('FFEBAC')*(.43*np.exp(-((k+.24)/.11)**2))
        path=[flare(u/42,k) for u in range(43)]+[flare(u/42,k+.017) for u in range(42,-1,-1)]
        d.polygon(pts(path),tuple(int(v) for v in col.clip(0,255)))
    for k in [.08,.17,.22,.78]:
        line([flare(k,u/18) for u in range(-18,19)],'744E23',1)
        line([flare(k+.02,u/18) for u in range(-18,19)],glow,.56)
    for side in [-1,1]:
        line([flare(k/40,side) for k in range(41)],bronze,.84)
    # Golden cavity with an oblique pool of reflected cloud light inside the rim.
    x0,y0=int((a-r-3)*S),int((b-r-3)*S)
    yy,xx=np.ogrid[y0:int((b+r+3)*S),x0:int((a+r+3)*S)]
    q=(xx/S-a)/r
    v=(yy/S-b)/r
    u0=(q*ax+v*ay)/.526
    v0=-q*ay+v*ax
    radial=np.hypot(u0,v0)
    u=np.clip((.56+.44*v0+.12*u0)*.85,0,1)
    base=mix(rgb('43230E'),rgb('CD7B17'),u**1.8)
    base=mix(base,rgb('FAD54A'),((v0+.17)/1.12)**3)
    base+=np.exp(-((v0-.71)**2+(u0-.04)**2)/.115)[...,None]*rgb('FFE5B6')
    base+=(np.exp(-((radial-.83)/.11)**2)*.28)[...,None]*rgb('FFD239')
    edge=surface('gold',.53+.47*np.sin((radial-.93)*30+v0*.8))
    edge+=np.exp(-((radial-.984)/.021)**2)[...,None]*rgb('FFEABB')
    base=mix(base,edge,(radial-.88)*100)
    base=mix(base,rgb('6E3624'),(radial-.997)*44)
    patch_rgb(x0,y0,radial<=1.017,base)
    line(arc(a,b,r*.883,r*.47,114,264,angle+90),sun,.95)
    line(arc(a,b,r*.96,r*.508,16,134,angle+90),cream,.65)


# Silver Horn: the rear return bends out into two flares. The primary bow goes
# behind the central shaft on its way back to the row of organ pipes.
back=curve([(722,362),(731,393),(803,357),(847,329)])
tube(back,13,shaded=.44)
tube(curve([(773,354),(798,342),(815,326),(850,358)]),13,shaded=.5)
bell(877,368,44,47,62)
bell(707,362,157,31,53)
column(X,268,18,168,'stone')
turned(X,267,[(0,12),(4,16),(7,19),(11,19),(15,17),(17,12)],'pearl',14)
for i in [-1,1]:
    for j in [0,5]:
        line(curve([(X+i*17,267),(X+i*(54-j),286),(X+i*25,288+j),(X,302-j)]),ink,2.1)
        line(curve([(X+i*17,267),(X+i*(54-j),286),(X+i*25,288+j),(X,302-j)]),sun,.88)
arcade(X,288,19.5,65,5)
mould(X,350,21,6,'bronze')
mould(X,355,24,13,'pearl')
arcade(X,368,21,24,5)
for v in [390,397]:
    mould(X,v,22.5,7,'navy')
arcade(X,404,21,18,7)
mould(X,420,24,4,'bronze')
# Fluted wall, mouth pieces and a swan-neck brace.
for j in range(9):
    u=j/8
    a=709+u*42
    b=272+22*sqrt(u)
    path=curve([(a,b),(a-5,305),(a-4,350),(a+5,357-23*u)],n=35)
    tube(path,3.55)
    disk(a,b,3.5,2.28,bronze)
    disk(a+.26,b-.76,3.13,1.95,sun)
    disk(a,b-.72,2.2,1.15,'4D472E')
for j in [0,1]:
    path=curve([(709-j,272),(711-j,280),(722,295),(751,294)])
    line(path,cream,1.25)
    line(path,ink,.4)
for v in [0,1]:
    line(curve([(747,298+v),(773,267+v),(829,305+v),(827,265+v)]),[steel,sun][v],1.22)
    line(curve([(748,299+v),(779,261+v),(828,297+v),(824,265+v)]),[ink,glow][v],1.05)
# The front bend is a broad, continuous casting with narrow engraved shoulders.
# Preserve the shaft for the occlusion of the two ends of the loop. The cut is
# below the crossing of the front tube, where both ends turn away from the viewer.
shaft_window=(int(767*S),int(334*S),int(813*S),int(383*S))
shaft_face=im.crop(shaft_window)
front=curve([(720,357),(733,331),(813,280),(841,301)],n=156)
bend=curve([(841,301),(869,322),(828,344),(792,359)],n=109)
heel=curve([(788,355),(750,378),(707,383),(720,357)],n=46)
path=np.concatenate([heel[:-1],front[:-1],bend])
radii=np.interp(np.arange(len(path)),[0,31,45,115,200,len(path)-1],[8,13.4,15,19,16,10])
tube(path,radii,returns=True)
# The bore turns behind the column, into shadow.
matte=Image.new('L',shaft_face.size,0)
edge=[(770,342),(810,334),(810,350),(814,355),(814,369),(811,369),
      (811,383),(769,383),(769,369),(766,367),(766,355),(769,352)]
ImageDraw.Draw(matte).polygon(pts([(u-767,v-334) for u,v in edge]),255)
im.paste(shaft_face,shaft_window[:2],matte)
for v,rad in [(353,22),(357,23.5),(363,23.3),(368,21)]:
    line(arc(X,v,rad,1.3,1,179),'5B392E90',.42)
n=np.gradient(front,axis=0)
n=np.stack([-n[:,1],n[:,0]],1)/np.linalg.norm(n,axis=1)[:,None]
for offset,c,width in [(-14,bronze,1.4),(-13,sun,1.2),(8,'FFF1AC',.76),(11,bronze,.57)]:
    line((front+offset*n)[13:-3],c,width)
for k in range(8):
    t=.062+.071*k
    index=round(t*155)
    a,b=front[index]+n[index]*-8.5
    angle=-66+45*t
    for f,c in [(1.26,ink),(1.13,sun),(1,steel),(.87,'111323'),(.63,'313449')]:
        poly(arc(a,b,5.25*f,2.77*f,angle=angle),c)
    line(arc(a,b,5.45,2.9,10,161,angle),glow,.86)
for i in range(2):
    line(curve([(829,289+i),(851,286+i),(866,278+i),(881,262+i)]),[steel,cream][i],1.23)
    line(curve([(833,291+i),(822,282+i),(782,291+i),(785,299+i)]),[bronze,sun][i],1.25)
    line(curve([(817,291+i),(804,287+i),(807,294+i),(828,294+i)]),[bronze,sun][i],.9)
# The hanging cup is in front of the lower return, not a cut through the tube.
for angle in [42,135]:
    line(arc(878,368,47,24,angle,angle+51,134),sun,1.18)


# Air-metal foundations and the Plasma Bell. Layered masonry gives scale at the horizon.
column(X,424,24,146,'stone')
mould(X,425,31,14,'bronze',12)
for j in range(-2,3):
    a=X+j*10
    rect(a-3,424,6,9,bronze)
    rect(a-2.5,424,4,8,'D89741')
    rect(a-2,426,3,3,shadow)
    line([(a-2,428),(a+1,428)],glow,.42)
mould(X,439,27,4,'pearl')
column(X,443,25,23,'navy',flutes=16)
arcade(X,467,24,23,9,'bronze')
turned(X,489,[(0,26),(1,26),(8,28.5),(19,28.5),(31,25)],'blue',facets=10)
for j in range(-3,4):
    a=X+j*7.7
    line([(a,489),(a+j*1.13,505),(a,518)],'192038',2.4)
    line([(a+1,490),(a+1+j*1.13,505),(a+1,518)],stone,.76)
mould(X,487,28,4,'bronze')
mould(X,518,28,6,'bronze')
for off in [-1,1]:
    line([(X+21*off,462),(X+32*off,467),(X+35*off,471)],ink,3)
    line([(X+21*off,462),(X+32*off,467),(X+35*off,471)],brass,1.4)
for r,col in [(1,ink),(.8,glow),(.62,'226466'),(.43,'64E3CD')]:
    poly([(X,451-7*r),(X+6*r,451),(X,451+10*r),(X-6*r,451)],col)
line(arc(X-22,459,24,8,0,350,30),bronze,3.5)
line(arc(X-22,459,24,8,0,350,30),glow,1.5)
for a,b,w,h,c in [(759,456,7,10,'FCFFBB'),(759,456,4.3,7,sun),(X-10,473,5,10,glow),
                  (X-10,473,4.2,9,'257D9A'),(X-10,471,3,7,'4CDBC2'),(X-10,497,3.3,6,brass),(X-10,497,2.5,5,'676ACC')]:
    disk(a,b,w,h,c)
line([(X-10,480),(X-10,509)],glow,.8)


def island(a,b,w,h,near=False):
    # Taper the underside into rock spurs with translucent crystal seams.
    cliff=['24314B','1D3450','314357','3F4A55','65747A','829187']
    def horizon(k):
        return h*(1-k*k)**.76*(.55+.18*sin(9*k)+.21*cos(16*k))
    poly([(a-w,b),(a+w,b),(a+w*.63,b+h*.3),(a-w*.59,b+h*.41)],cliff[1])
    for k in range(int(w*1.6)):
        f=R(-.998,.998)
        u=a+w*f
        t=b+horizon(f)*R(.63,1.19)+R(1,6)
        size=R(.3,min(w*.2,13))
        v=u+R(-6,4)
        col=pick(cliff)
        poly([(u-size,b-1),(u+size,b-1),(v+size*.7,t-7),(v,t),(v-size*.7,t-5)],col)
        poly([(u+size,b),(v+size*.7,t-7),(v,t),(u+size*.39,b)],pick(cliff[2:])+'9A')
        if not near:
            for i in range(16):
                q=R(-size*.7,size*.7)
                j=R(b,max(b,t-4))
                line([(u+q,j),(u+q+R(-2,1.5),min(t,j+R(1,10)))],pick(cliff+['ADAC86','5A7D48'])+'BF',R(.3,2))
        if k%13==0:
            line([(u+size,b),(v,t)],'A1BAA4',.7)
        if k%22==0:
            poly([(u,t-19),(u+4,t-8),(u-1,t+12),(u-3,t-10)],'74B7CC',cold,.36)
            line([(u,t-10),(u-1,t+12)],'E2F8FF')
        for j in range(3):
            disk(u,b+R(-2,4),R(.25,3),R(1,6),pick(['193E47','165650','187457','5E8450','96AB51']))
    disk(a,b-2,w,min(9,w*.075),'678144')
    for i in range(int(w*6)):
        f=R(-1,1)
        u=a+f*w
        v=b-2+R(-1,1)*min(9,w*.075)*sqrt(1-f*f)
        disk(u,v,R(.6,6),R(.3,1.5),pick(['3F6748','3B844C','94AB48','B4BC52','D1CF64','F9E67E']))
    if near:
        return
    # Mountain folds at the distant rim of the continent.
    for i in range(3):
        ridge=[]
        for k in range(188):
            u=a-w+2*w*k/187
            t=(u-a)/w
            peak=65*max(0,1-abs(t-.19+i*.08)*3.3)+28*max(0,1-abs(t+.42)*4)+31*max(0,1-abs(t-.67)*6)
            v=b-9-(1-.36*i)*(peak+7*sin(t*16)+6*cos(t*33)+R(-5,5))*(1-abs(t)**3)
            ridge.append((u,v))
        poly(ridge+[(a+w,b-5),(a-w,b-5)],['5995A1','4E8786','487564'][i])
        for k,(u,v) in enumerate(ridge[1:-2]):
            poly([(u,v),ridge[k+2],(u+R(-2,17),b-7)],pick(['516A7B','6B97A5','B6BD83','CCE4BC','8DAB8A'])+'8D')
            if v<b-39:
                poly([(u,v),ridge[k+2],(u+R(-2,14),v+R(3,14))],pick([sun,'CFE7D3','FCF2D2','BBDADE']))
    for i in range(1250):
        u=a+R(-.99,.99)*w
        v=b+R(-7,1)-11*abs(cos(u*.05))**3
        r=R(.3,3.8)
        disk(u,v,r,r,pick(['114655','38716A','42775D','628E54']))
        disk(u+1,v-r*.6,r*.78,r*.7,pick(['5ABA66','70C970','B6DA65']))
    # Elevated island: a rim of meadows and the white skyline above the port.
    for i in range(51):
        u=958+R(-37,37)
        h=R(5,42)*(1-abs(u-958)/49)
        w0=R(.9,4)
        v=427-h
        col=pick(['367199','3F808A','76A3A1','CBD9CF'])
        rect(u,v,w0,h,col)
        rect(u+.68*w0,v,w0*.53,h,'ECF3DB')
        line([(u,v),(u+w0,v)],sun,.74)
        if i%4==0:
            line([(u+.75,v),(u+.75,v-7)],cream,.6)
        for j in range(int(h/2.5)):
            line([(u+.22,v+1+j*2.5),(u+w0*.39,v+1+j*2.5)],'BFE7E7',.47)
    poly([(916,426),(992,421),(989,433),(956,439),(928,432)],'305855')
    for i in range(130):
        u=R(919,993)
        disk(u,426+R(-2,3),R(.4,4),R(.6,2.8),pick(['116344','38854F','61AA65','75BA5C']))
    # The port catches the morning light.
    for u,v in [(a-w*.67,b-3),(a-w*.28,b-1),(a+w*.43,b-3)]:
        for j in range(54):
            q=u+R(-27,27)
            size=R(.75,3.5)
            h=R(2,16)*(1-abs(q-u)/42)
            rect(q,v-h,size+1,h,'654345')
            rect(q+1,v-h,size*.68,h,cream)
            poly([(q-1,v-h),(q+size*.51,v-h*1.6),(q+size+2,v-h)],pick(['895038','AD6647','45616A']))
            line([(q,v-h),(q+size,v-h)],sun,.5)
            rect(q+1,v-h+1,.75,1,bronze)
        spire(u+4,v,2,27)
        spire(u+12,v,1.3,18)
    for k in range(1500):
        u=a+R(-.995,.995)*w
        v=b+R(1,7)
        disk(u,v,R(.3,2.4),R(.25,1.2),pick(['62B94F','3F9C49','374D43','207752','D4C956','F9E67E']))
    for i in range(215):
        u=a+R(-.88,.82)*w
        v=b+R(3,10)
        line([(u,v),(u+1,v+R(.2,17))],pick(['164C34','628B4D','4B6D44'])+'A0',R(.3,1.1))
    for u in [a-76,a-79,a+24,a+27,a+31]:
        for i in range(22):
            q=u+R(-1,2)
            line([(q,b+2),(q-1,b+15),(q+R(-4,1),b+R(53,114))],pick(['D1FCFF80','89DDF28E','E5FBFF86']),R(.1,.77))


island(1015,442,197,88)
for args in [(699,446,42,38),(614,461,18,18),(651,449,7,9),(711,483,12,17),
             (841,507,18,24),(869,497,12,21),(745,523,24,22),(780,528,45,68)]:
    island(*args,near=True)
for i in range(3):
    path=curve([(724,442+i),(746,453+i),(762,452+i),(769,442+i)])
    line(path,ink,.5)
# Vegetation on the suspended islets and a band of exposed buttresses.
for a,b,w in [(697,446,34),(745,523,20),(840,509,16),(610,461,15)]:
    for i in range(54):
        u=a+R(-w,w)
        h=R(1,13)*sqrt(1-((u-a)/w)**2)
        line([(u,b),(u+1,b-h)],shadow)
        disk(u,b-h,h*.44,h*.33,pick(['234452','326458','657F40']))
        disk(u+1,b-h-2,h*.33,h*.24,pick(['6DAD40','799632','D5DA4B']))
# Crystal teeth under the surviving wing, sunlit along their edges.
for a,b,h in [(848,458,22),(882,471,24),(892,471,16),(918,481,22),(967,478,16),(1081,470,31)]:
    poly([(a-9,b-11),(a+7,b-9),(a+6,b+4),(a,b+8),(a-5,b+3)],'354058')
    poly([(a-5,b),(a+6,b+1),(a+2,b+h)],'24438A','BCDDFF',.66)
    poly([(a,b+3),(a+6,b+1),(a+2,b+h)],'88BAF1')
    line([(a-3,b+2),(a+2,b+h)],'A5F0FF')
clouds([(1096,582,210,88),(942,607,216,49),(626,595,169,68),(464,567,140,77),
        (281,589,196,74),(49,574,205,97)],.97,.94,True)
# Distant birds establish scale against the sky.
for a,b,w in [(578,256,7),(601,241,4),(622,234,3),(543,258,5),(957,215,5),(978,211,4),(991,186,7),(962,200,2)]:
    poly([(a-w,b-w*.6),(a-w*.36,b-w*.45),(a,b),(a+w*.36,b-w*.75),(a+w,b-w*.8),(a+w*.45,b-w*.49),(a,b+w*.28)],shadow)
# Haze, bounced light and soft halation on the gilt edges.
for a,b in [(839,297),(802,300),(871,239),(715,259),(929,430),(679,445),(790,136),(803,96)]:
    for r in range(18,1,-1):
        disk(a,b,r,r,'FFDA690B')
    disk(a,b,1.5,1.5,'FFFFFE')
    line([(a-7,b),(a+7,b)],'FFFCE6')
    line([(a,b-9),(a,b+9)],'FFFCE6')
z = np.asarray(im,dtype='f')
z += np.exp(-np.hypot(x-790,y-139)[...,None]/10)*rgb('A95422')
z += np.exp(-np.hypot(x-759,y-456)[...,None]/6)*rgb('EEAD36')
z += np.exp(-np.hypot(x-908,y-345)[...,None]/62)*rgb('392617')
z += np.exp(-np.hypot(x-781,y-86)[...,None]/52)*rgb('162D45')
z = mix(z,rgb('071D43'),.47*((650-x)/295).clip(0,1)*np.exp(-((y-235)/245)**2))
z = mix(z,rgb('08172E'),.24*(1-y/171))
# Unify hard lines and background brushwork. Give the painted surfaces a slight tooth.
z += np.clip(1-np.hypot((x-790)/288,(y-345)/383),0,1)[...,None]*fbm(3,6,3)[...,None]*4
# Drifting veils of cirrostratus wrap the mid-levels of the tower.
fiber=fbm(44,4,5)
field = y-216-(x-810)*.047-6*np.cos((x-750)/45)
cloudline = (np.exp(-(field/12)**2)*.57+np.exp(-((field-25)/5)**2)*.17)
cloudline *= np.exp(-((x-737)/146)**2)*(.91+.42*fiber)
z = mix(z,rgb('A5CAEF'),cloudline)
z += (np.exp(-((y-105)/55)**2 - ((x-794)/114)**2)*.09)[...,None]*rgb('C0D4FA')
z += rng.standard_normal((H,W,1),dtype='f')*3.9
canvas(z)
im = im.resize((2240,1116),Image.Resampling.LANCZOS)
im.save(out/'SolCiel.jpg',quality=96,subsampling=0)

# Translucent low cloud bank, wider than the viewport so its ends never enter the picture.
noise = fbm(69,18,7)
height = 486 + 27*np.cos(x/80) + 10*np.sin(x/143) + noise*10 - y
weight = np.clip(np.exp(-np.abs(height)/23)*(.64+.2*noise),0,1)
weight *= ((y-387)/60).clip(0,1) * ((558-y)/32).clip(0,1)
color = mix(rgb('89ABCB'),rgb('FFFFF0'),(height+39)/42+noise*.11)
cloud = Image.fromarray(np.dstack((color,weight*238)).astype('uint8'))
cloud.crop((0,384*S,W,H)).resize((1752,218),Image.Resampling.LANCZOS).save(out/'Mist.png')


# Crystal emblem for the taskbar and Explorer
im = Image.new('RGBA', (512, 512))
d = ImageDraw.Draw(im)
d.rounded_rectangle((12, 12, 499, 499), radius=106, fill='#0e213a', outline='#e5c282', width=11)
for i in [125, 166]:
    d.ellipse((256 - i, 256 - i, 256 + i, 256 + i), outline='#c39a61', width=6)
for a in [1, -1]:
    for b in [1, -1]:
        d.polygon([(256 + a * x, 256 + b * y) for x, y in [(205, 0), (117, 26), (58, 112), (63, 57)]], fill='#ffdc96')
for u, v, c in [(107, 222, '#11243f'), (95, 209, '#fff2c7'), (77, 172, '#14223c'), (57, 125, '#70e1e9'), (22, 77, '#fff9e4')]:
    d.polygon([(256 - u, 256), (256, 256 - v), (256 + u, 256), (256, 256 + v)], fill=c)
im.save(out / 'Mark.ico', sizes=[(i, i) for i in [16, 24, 32, 48, 64, 128, 256]])
