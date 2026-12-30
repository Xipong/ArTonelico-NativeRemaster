"""Dawn at Sol Ciel. Paint the Windows launcher cover at 3x into AGENT_OUT_DIR.

This is a cropped, illustrative side view: the upper mast continues off the page.
All geometry is drawn here, not loaded from a game resource or an external image.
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
metal = [ink,'575166','95704F','AC8765','DAB67A','FADEA6','FFEDBE','D39554','7C5143']
silver = [ink,'273752','455872','738A9A','ACB4BA','EDF5E4','FFFBE3','A4ABAC','58657A']


def shaft(a,b,w,h,colors=metal):
    # Facets, seams and interrupted filigree. w is a radius.
    for i,c in enumerate(colors):
        rect(a-w+2*w*i/len(colors),b,2*w/len(colors),h,c)
    for i in range(int(w*h/6)):
        v = R(0,h)
        rect(a+R(-w,w),b+v,R(.2,1.2),R(0,min(h-v,h*.32)),pick([ink,steel,cream,sun,shadow])+'44')
    for i in range(int(w*.52)):
        p=a+R(-.99,.99)*w
        line([(p,b),(p,b+h)],pick([sun,ink,steel])+'99',.4)
    line([(a-w,b),(a-w,b+h)],ink,.85)
    line([(a+w,b),(a+w,b+h)],sun,.57)


def ring(a,b,w,h=4,f=metal):
    disk(a,b+h,w,w*.126,ink)
    shaft(a,b,w,h,f)
    for j in range(3):
        line(arc(a,b+h-j*.75,w,w*.123,0,180),[ink,f[2],f[5]][j],.85)
    disk(a,b,w,w*.12,f[4])
    line(arc(a,b,w,w*.12,0,180),ink,1.05)
    line(arc(a,b+.64,w,w*.12,0,180),f[6],.7)
    for k in range(13):
        t=k*pi/12
        q=a+w*cos(t)
        r=b+sin(t)*w*.12
        line([(q,r+.75),(q,r+h-.35)],ink,.6)
        if k%2:
            disk(q,r+h*.5,1,1,brass)
            disk(q+.2,r+h*.5,.34,.45,sun)


def pillar(a,b,w,h):
    shaft(a,b,w,h)
    for off in [-.63,.02,.68]:
        cx=a+off*w
        dx=w*(.28 if off==.02 else .185)
        for r,col in [(1,ink),(.87,cream),(.75,bronze),(.64,shadow),(.46,'7E7267')]:
            poly([(cx,b+h*(.5-.46*r)),(cx+dx*r,b+h*.3),(cx+dx*r,b+h*.8),
                  (cx,b+h*(.5+.45*r)),(cx-dx*r,b+h*.8),(cx-dx*r,b+h*.3)],col)
        disk(cx,b+h*.51,dx*.32,h*.052,glow)
        disk(cx,b+h*.51,dx*.21,h*.035,ink)
    ring(a,b,w*1.12,3)


def shard(a,b,dx,h):
    q = a+dx
    pts = [(a,b),(a+dx*.38-5,b+h*.64),(q-4,b+h*.84),(q,b+h),(q+6,b+h*.81),(a+dx*.48+4,b+h*.55)]
    poly(pts,'D0E1FF','465592',.75)
    poly([pts[0],pts[1],pts[2],pts[3],(q+1,b+h*.73)],'8075C4')
    poly([pts[3],(q+1,b+h*.73),pts[0],pts[5]],'F0FFFF')
    poly([pts[0],pts[1],(a+dx*.51,b+h*.72)],'A5F8FF')
    line([pts[0],pts[5],pts[4]],'FFFCEA',1)


def spire(a,b,w,h):
    shaft(a,b-h*.72,w,h*.72,silver)
    poly([(a-w,b-h*.64),(a,b-h),(a+w,b-h*.64)],steel)
    line([(a,b-h),(a+w,b-h*.64)],sun,.65)
    ring(a,b-h*.39,w*1.42,2,silver)


# Frozen upper section: cut across the mast instead of shrinking the upper world into a spire.
shaft(X,-3,6,104,silver)
for v in [9,20,68,88]:
    ring(X,v,8.5,2,silver)
for side in [-1,1]:
    line([(X+6*side,13),(X+24*side,46),(X+19*side,58),(X+6*side,60)],ink,3)
    line([(X+6*side,13),(X+24*side,46),(X+19*side,58),(X+6*side,60)],glow,1.3)
    spire(X+17*side,57,1.55,21)
for _ in range(11):
    spire(X+R(-14,14),57,R(.45,2),R(12,33))
ring(X,57,21,5)
for i in range(18):
    a = X+R(-13,13)
    h=R(18,44)
    poly([(a-4,115),(a,115-h),(a+4,115)],pick(['757FAA','F5FCFF','91D0EC','D3FFFF']),steel,.5)
    line([(a,115-h),(a+3,115)],sun,.65)
ring(X,112,23,6,silver)
# The Ardel crystal sits in open air. No shaft connects the two halves.
path=arc(X,139,27,9,180,360,-24)
line(path,bronze,4)
line(path,glow,2)
for off in [-1,1]:
    shard(X+29*off,164,22*off,-68)
shard(X-16,164,-3,-69)
poly([(X,119),(X+13,137),(X,157),(X-13,137)],'FFB538',cream,.9)
poly([(X,119),(X+13,137),(X-13,137)],'FFFAD5')
poly([(X,119),(X+3,137),(X,157),(X-7,137)],'FFFFFF')
line(arc(X,139,27,9,0,180,-24),bronze,4)
line(arc(X,139,27,9,0,180,-24),glow,2.4)
line(arc(X,139,27,9,0,180,-24),sun,.6)
line([(X,119),(X+13,137),(X,157),(X-13,137),(X,119)],"F5994C",.85)
# Inferia: opened shell, rubble and a scar spiralling around the exposed core.
shaft(X,164,10,78,silver)
ring(X,161,19,6,silver)
ring(X,174,13,3,silver)
shaft(X,181,15.5,45,silver)
ring(X,181,16,5,silver)
poly([(X-16,186),(X+4,194),(X+11,205),(X-8,226),(X-19,219),(X-13,206),(X-19,194)],'141629')
for i in range(115):
    a,b=R(-18,6),R(193,221)
    a+=X-(R(0,29) if i%4==0 else 0)
    w=R(.35,2.7)
    poly([(a,b),(a+w,b-2),(a+w*1.4,b+1),(a-w,b+w)],pick([ink,'42394D','152039','252340',steel]))
    if i%3==0:
        line([(a+w,b-2),(a+w*1.4,b+1)],stone)
ring(X,225,22,6,silver)
for offset in [-14,0,14]:
    shaft(X+offset,232,3.8,46,silver)
    ring(X+offset,245,5,3,silver)
    ring(X+offset,268,5,3,silver)
for off,v,w in [(-81,243,29),(-48,240,16),(-18,237,17),(25,235,18),(61,232,24),(96,228,20),
                (89,247,33),(40,251,31),(0,255,28),(-34,262,24),(-67,266,24),(-102,270,24)]:
    a = X+off
    ring(a,v,w,3.7,silver)
    disk(a,v-.5,w*.98,w*.103,cream)
    disk(a,v-.5,w*.89,w*.083,'D1D1BA')
    line(arc(a,v-.5,w*.77,w*.068),stone,.5)
    disk(a,v-.9,w*.51,w*.048,sun)
ring(X,277,22,7,silver)
# Silver Horn. Bend a stack of enamel and gold bands into curved pipes.
def tube(points,r,colors=None):
    p = np.asarray(points, dtype='f')
    tang = np.gradient(p,axis=0)
    n = np.stack([-tang[:,1],tang[:,0]],1)
    n /= np.maximum(.001,np.linalg.norm(n,axis=1)[:,None])
    if n[len(n)//2,1]<0:
        n=-n
    stops = colors or [(-1,ink),(-.94,'A35536'),(-.83,'F1B449'),(-.62,'FFE989'),(-.5,'FFFCDC'),
                        (-.36,'FFE891'),(-.17,'FBC549'),(.15,'D77D28'),(.49,'8A3921'),
                        (.79,'512439'),(.9,'E6A350'),(.94,ink)]
    for i,(t,col) in enumerate(stops):
        u=stops[i+1][0] if i+1<len(stops) else 1
        poly(list(p+n*t*r)+list((p+n*u*r)[::-1]),col)


def bell(center,angle,r,length):
    # Flared mouth with shaded interior, foreshortened rim and inlaid lip.
    a,b=center
    t=radians(angle)
    ax,ay=cos(t),sin(t)
    def flare(k,side):
        v = (1-k)*length
        u = side*r*(.23+.77*k**2.5)
        return (a-v*ax-u*ay,b-v*ay+u*ax)
    for i,c in enumerate([ink,'FDF0A9','CE752F','F5AA3D','FFD964','FFFFCF','FFEEA2','FFCB4E','C16B27','7C3023','482035',ink]):
        s0 = (i-6)/6
        poly([flare(k/30,s0) for k in range(31)]+[flare(k/30,s0+.18) for k in range(30,-1,-1)],c)
    for k in [.04,.18,.84,.91]:
        line([flare(k,t/15) for t in range(-15,16)],bronze,1)
    for f,c in [(1.04,ink),(1,glow),(.96,'FEAB3A'),(.91,bronze),(.86,'542037'),(.74,'311D35'),(.56,'161731')]:
        poly(arc(a,b,r*f,r*f*.41,angle=angle+90),c)
    line(arc(a,b,r*.98,r*.41,152,282,angle+90),sun,1.3)
    line(arc(a,b,r*.8,r*.31,4,135,angle+90),brass,1)


tube(arc(X,344,62,23,150,367,-26),11)
tube(curve([(790,367),(834,328),(847,358),(855,364)]),12)
bell((864,366),40,43,58)
bell((737,389),139,18,30)
pillar(X,282,17,64)
pillar(X,349,19,49)
ring(X,391,21,6,silver)
pillar(X,397,19,40)
ring(X,428,24,7)
ring(X,432,26,6,silver)
ring(X,436,30,7)
tube(arc(X-2,324,49,20,199,390,-18),7)
for i in [-1,1]:
    line(curve([(733+i*5,339),(719,284+i*10),(835,284+i*12),(839+i*5,326)]),steel,2.4)
    line(curve([(733+i*5,339),(719,284+i*10),(835,284+i*12),(839+i*5,326)]),sun,.8)
# Pan pipes and raised braces.
for j in range(8):
    a=727+j*4.25
    b=294+j*3.6
    tube([(a,b),(a+2,337),(a+7,374-5*j)],2.65)
    disk(a,b,2.75,1,bronze)
    line([(a-2,b+1),(a+2,b+1)],sun,1)
line([(726,323),(741,337),(759,341)],ink,3)
line([(726,322),(741,336),(759,340)],glow,2)
tube(arc(X-2,343,60,21,-4,179,-26),12)
for r,col in [(3.7,ink),(2.9,brass),(1.6,sun)]:
    for a,b in arc(X-2,343,60,21,17,156,-26)[::17]:
        disk(a,b,r,r,col)
line(arc(X-2,339,60,19,18,163,-26),sun,1.35)
for i in range(3):
    line(curve([(754,317+i*2),(790,296+i*4),(836,333+i*3),(842,318+i*3)]),pick([cream,'FAFBD8',cold]),.85)

# Lower terraces disappear into cloud; only the surviving wing has a continuous horizon.
shaft(X,441,23,123)
ring(X,447,32,8)
ring(X,458,26,4)
ring(X,482,26,4)
ring(X,514,31,9)
for j in range(5):
    a=X+10*j-20
    disk(a,500,6,14,ink)
    disk(a+1,500,4,13,'355484')
    disk(a+2,496,1.8,5,'BBDCE5')
line(arc(X-13,468,29,9,0,350,28),bronze,4)
line(arc(X-13,468,29,9,0,350,28),glow,1.6)
disk(X-21,465,9,10,'FFCF67')
disk(X-21,465,6,8,'FFF6A4')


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
            disk(u,b+R(-2,4),R(.25,3),R(1,6),pick(['193E47','335742','407052','5E8450','96AB51']))
    disk(a,b-2,w,min(9,w*.075),'678144')
    for i in range(int(w*6)):
        f=R(-1,1)
        u=a+f*w
        v=b-2+R(-1,1)*min(9,w*.075)*sqrt(1-f*f)
        disk(u,v,R(.6,6),R(.3,1.5),pick(['3F6748','718D44','94AB48','B4BC52','D1CF64','F9E67E']))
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
        disk(u,v,r,r,pick(['194452','38716A','42775D','628E54']))
        disk(u+1,v-r*.6,r*.78,r*.7,pick(['81AC51','A7C665','C3D769']))
    # The port catches the evening light.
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
        disk(u,v,R(.3,2.4),R(.25,1.2),pick(['90AB46','88A948','374D43','56734B','D4C956','F9E67E']))
    for u in [a-76,a-79,a+24,a+27,a+31]:
        for i in range(22):
            q=u+R(-1,2)
            line([(q,b+2),(q-1,b+15),(q+R(-4,1),b+R(53,114))],pick(['D1FCFF80','89DDF28E','E5FBFF86']),R(.1,.77))


island(1006,442,194,88)
for args in [(699,446,42,38),(614,461,18,18),(651,449,7,9),(711,483,12,17),
             (841,507,18,24),(869,497,12,21),(745,523,24,22),(780,528,45,68)]:
    island(*args,near=True)
for i in range(3):
    path=curve([(724,442+i),(758,453+i),(783,452+i),(807,442+i)])
    line(path,ink,.5)
# Vegetation on the suspended islets and a band of exposed buttresses.
for a,b,w in [(697,446,34),(745,523,20),(840,509,16),(610,461,15)]:
    for i in range(54):
        u=a+R(-w,w)
        h=R(1,13)*sqrt(1-((u-a)/w)**2)
        line([(u,b),(u+1,b-h)],shadow)
        disk(u,b-h,h*.44,h*.33,pick(['234452','326458','657F40']))
        disk(u+1,b-h-2,h*.33,h*.24,pick(['9EAB37','799632','D5DA4B']))
for i in [-1,1]:
    line([(X+12*i,398),(X+21*i,422),(X+24*i,426)],bronze,3)
    line([(X+12*i,398),(X+21*i,422),(X+24*i,426)],glow,1)
clouds([(1096,582,210,88),(942,607,216,49),(626,595,169,68),(464,567,140,77),
        (281,589,196,74),(49,574,205,97)],.97,.94,True)
# Distant birds establish scale against the sky.
for a,b,w in [(578,256,7),(601,241,4),(622,234,3),(543,258,5),(957,215,5),(978,211,4),(991,186,7),(962,200,2)]:
    poly([(a-w,b-w*.6),(a-w*.36,b-w*.45),(a,b),(a+w*.36,b-w*.75),(a+w,b-w*.8),(a+w*.45,b-w*.49),(a,b+w*.28)],shadow)
# Haze, bounced light and soft halation on the gilt edges.
for a,b in [(837,306),(813,348),(861,244),(714,267),(929,430),(679,445),(790,136),(803,96)]:
    for r in range(18,1,-1):
        disk(a,b,r,r,'FFDA690B')
    disk(a,b,1.5,1.5,'FFFFFE')
    line([(a-7,b),(a+7,b)],'FFFCE6')
    line([(a,b-9),(a,b+9)],'FFFCE6')
z = np.asarray(im,dtype='f')
z += np.exp(-np.hypot(x-790,y-139)[...,None]/12)*rgb('FFC46E')
z += np.exp(-np.hypot(x-770,y-465)[...,None]/6)*rgb('EEAD36')
z += np.exp(-np.hypot(x-908,y-345)[...,None]/60)*rgb('6F4524')
z += np.exp(-np.hypot(x-781,y-86)[...,None]/52)*rgb('162D45')
z = mix(z,rgb('071D43'),.47*((650-x)/295).clip(0,1)*np.exp(-((y-235)/245)**2))
z = mix(z,rgb('08172E'),.24*(1-y/171))
# Unify hard lines and background brushwork. Give the painted surfaces a slight tooth.
z += np.clip(1-np.hypot((x-790)/288,(y-345)/383),0,1)[...,None]*fbm(3,6,3)[...,None]*4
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
