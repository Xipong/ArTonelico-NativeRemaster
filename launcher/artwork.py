"""Illustrate the song listener and the sky in SVG. Rasterize off-screen with Chrome.

Use a disposable output directory. Artwork is a build input, not a build step.
"""
from pathlib import Path
import math as m
import os
import random
import subprocess

from PIL import Image, ImageDraw
import numpy as np

out = Path(os.environ['AGENT_OUT_DIR'])
rng = random.Random(72)
R = rng.uniform
art = ['<svg xmlns="http://www.w3.org/2000/svg" width="3360" height="1674" viewBox="0 0 1120 558" stroke-linejoin="round" stroke-linecap="round">']
add = art.append


def grad(name, colors, direction='x2="0%" y2="100%"'):
    add(f'<linearGradient id="{name}" {direction}>')
    for i, col in enumerate(colors.split()):
        add(f'<stop offset="{i/(len(colors.split())-1):.3f}" stop-color="#{col}"/>')
    add('</linearGradient>')


def paint(color):
    if color == '-':
        return 'none'
    return 'url(#' + color[1:] + ')' if color.startswith('$') else '#' + color


def p(path, fill, stroke='-', width=1, opacity=1):
    add(f'<path d="{path}" fill="{paint(fill)}" stroke="{paint(stroke)}" stroke-width="{width}" opacity="{opacity}"/>')


def line(path, stroke, width=1, opacity=1):
    p(path, '-', stroke, width, opacity)


def circle(x, y, r, fill, stroke='-', width=1, opacity=1):
    add(f'<circle cx="{x}" cy="{y}" r="{r}" fill="{paint(fill)}" stroke="{paint(stroke)}" stroke-width="{width}" opacity="{opacity}"/>')


def group(transform='', opacity=1):
    add(f'<g transform="{transform}" opacity="{opacity}">')


def end():
    add('</g>')


def star(x, y, r, color):
    group(f'translate({x} {y}) scale({r})')
    p('M0 -1Q.08 -.07 .6 0Q.08 .07 0 1Q-.08 .07 -.6 0Q-.08 -.07 0 -1', color)
    end()


ink = '292538'
navy = '112E42'
sea = '008C9A'
gold = 'BD7936'
pearl = 'FFFDF3'
red = '762237'
grad('paper', 'F9F7EE FFFEF8 F8F6EB')
grad('aqua', '007487 16B4C0 72D8D1 E3EFD9')
grad('brass', 'FFF6AA D79745 B36739 FCC46B FFEFC0 B16A2B', 'x2="28%" y2="100%"')
grad('lock', 'FFAD75 F46148 DA2A33 AF1936 521938')
grad('carmine', 'F85441 E12B30 B51234 561936 291A37', 'x2="73%" y2="85%"')
grad('flare', 'FFD392 FF8C54 F74535 C91935 751E3A', 'x2="33%" y2="89%"')
grad('skin', 'F8A078 FFE1BC FFFFF2 FFF1DA FFC597', 'x2="85%" y2="40%"')
grad('silk', 'FFFDF0 FFFFF9 BBD4D4 769EAE', 'x2="100%" y2="45%"')
grad('blue', '28445B 0E324A 09162C')
grad('gem', '022F49 007585 04C4B9 BAFFEF')
# A rising sun, interrupted orbits, and fragments of the paper's edge.
p('M0 0H1120V558H0Z', '$paper')
circle(952, 282, 388, '$aqua')
for r, color, w in [(393,'FFFFFF',1),(398,'AE763C',.7),(404,'CEAD6A',.6),(434,'C49A5C',.55),(355,'F7EDBC',1),(351,'FFFEF0',.5)]:
    circle(952,282,r,'-',color,w,.76)
for i in range(-72,85):
    group(f'translate(952 282) rotate({i*.94})')
    line('M-399 0h'+str(10 if i%10==0 else 4),'BF975E',.65)
    if not i%20:
        circle(-434,0,4,'FFFDF2','B98845',.9)
    end()
# Hand cut wind and clouds.
p('M500 394Q555 362 620 361L596 356Q625 334 650 337C659 278 701 254 739 273Q785 210 827 245V590H480Z','FAF9EF')
p('M587 560L550 466Q605 451 678 411L620 426Q741 368 787 312Q854 328 912 276V558Z','90DADD')
p('M566 179Q617 177 698 137L630 149Q719 122 793 65Q704 153 540 179','FFFBDB','-',0,.61)
p('M829 0Q774 47 668 84Q742 56 785 7L772 39Q795 23 800 0','FFFBDB','-',0,.56)
p('M1120 22L1120 106Q1079 91 1030 125Q1053 92 1084 94L1054 88Q1080 89 1120 22','FFFCE6')
for i in range(330):
    angle=R(1.7,4.7)
    r=R(278,387)
    a,b=952+m.cos(angle)*r,282+m.sin(angle)*r
    circle(a,b,R(.2,1.8),'FFF7D6','-',0,R(.42,1))
for a,b,r in [(612,189,9),(591,247,4),(672,55,9),(630,121,5),(1003,31,9),(584,286,3),(566,131,12),(483,462,5),(390,101,6)]:
    star(a,b,r,'FFFFE4' if a>580 else 'C8974C')
for a,b,r in [(477,104,4),(513,421,6),(555,325,8),(531,347,5),(431,82,2),(520,123,7)]:
    group(f'translate({a} {b}) scale({r})')
    p('M-1 -.5Q-.45 -.68 0 -.16Q.38 -.86 1.15 -1Q.25 -.5 0 .11Q-.49 -.42 -1 -.5', '184C58')
    end()
# The figure faces the light. Long hair behind her shoulders.
group('rotate(11 805 228)')
p('M795 136C954 79 1050 199 1204 1Q1185 89 1088 137C1147 116 1184 62 1225 63L1251 535L701 667C615 571 721 473 753 389Q799 312 795 136', '$carmine',ink,2)
p('M731 307C779 416 595 481 665 604Q583 535 665 449C579 554 509 456 452 546C487 453 615 535 697 367Z', '$lock',red,1.3)
p('M720 299Q765 357 667 471Q756 395 720 299','FFAE70')
p('M705 326C719 425 569 448 601 572Q539 494 652 424Q706 389 705 326', '$flare',red,1.25)
p('M708 323C730 415 480 475 579 540C491 495 609 439 638 420C693 385 700 350 708 323','ED4939')
p('M864 92C1036 138 1076 22 1196 64C1051 37 1020 219 856 188Z','$flare',red,1.5)
p('M913 133C1063 181 1109 -43 1270 31C1112 -18 1097 167 964 171C1110 182 1140 18 1239 46Q1158 64 1101 163C1172 138 1190 104 1233 103C1168 130 1163 204 997 221Z','$lock',red,1.3)
p('M899 162C1142 222 1082 49 1270 82Q1200 80 1144 182C1201 152 1251 157 1280 183L1158 310Q1000 315 899 162','$carmine',red,2)
p('M934 169C1057 208 1124 114 1152 96Q1053 231 934 169','FFBC78')
p('M951 196C1076 273 1209 133 1297 220C1185 155 1087 310 963 234C1032 284 1121 262 1232 285Q1091 339 954 290Z','$flare',red,1.8)
p('M933 211C1005 314 1130 243 1251 313C1135 282 1068 376 944 286C1042 398 1166 277 1294 370Q1156 327 1079 388C1194 352 1220 421 1266 416L1255 518Q1097 474 934 429Z','$carmine',ink,2)
p('M947 257Q1011 349 1142 352Q1015 367 947 257M977 278Q1073 342 1182 298Q1062 358 977 278','ED3D3C')
p('M1015 336Q1078 430 1265 459Q1126 431 1015 336','F7824D')
p('M963 93C1093 80 1083 2 1206 5C1074 -4 1081 71 963 93','FF523E')
line('M954 115C1084 103 1078 -31 1277 26M942 248C1086 357 1179 203 1280 279M953 208C1078 261 1179 144 1283 224','FFD79E',1.25)
# Neck and shoulders
p('M748 287Q785 360 739 417L700 461L937 457L914 355Q873 341 875 237Z','$skin',ink,2.1)
p('M757 312Q780 354 740 412L810 362L864 290L848 220Z','C3655B')
p('M745 401Q798 377 836 306Q810 402 873 450L739 419Z','F3A072')
p('M779 384Q785 412 833 434Q771 423 779 384','FFDCAD')
# Face
p('M654 165Q659 100 769 90C929 67 917 240 836 279Q806 313 708 350C681 360 682 334 672 321C667 315 652 313 656 299L654 294Q646 291 649 279L651 271L627 262Q618 257 627 251Q651 222 654 208Q650 185 654 165Z','$skin','542637',1.8)
p('M654 175L672 218Q685 194 722 188L672 226Q686 213 704 214L740 180Q746 215 732 243L811 169L785 266L842 220L817 104L735 89Z','F4AB83')
p('M755 318Q784 286 801 255L817 290L779 322L708 349Z','F29E74')
p('M665 266Q673 263 675 269Q670 265 665 268','BE6255')
p('M627 258L651 268L664 265Q658 273 650 272Z','FFB38D')
p('M650 290L670 293L681 289L666 300L655 299Z','E87365')
p('M657 303L673 301Q669 312 657 303','F7997C')
p('M651 293Q663 296 678 290Q665 298 654 296','7D3540')
line('M661 301L668 301','FFFAE3',2)
line('M662 312Q669 312 674 317','DB7355',1.2)
p('M670 193Q687 171 735 192Q697 182 670 193','9A3432')
p('M669 220Q694 226 726 202Q701 229 669 222','D18169')
p('M671 221Q690 235 733 210L726 217L743 208Q739 217 721 223L732 222Q727 227 712 227L721 230Q713 231 706 229Q680 233 671 221','391D2C')
p('M695 228L707 236L701 228M706 227Q716 234 719 233L714 227M722 222Q735 222 744 213L735 222Z',ink)
line('M681 236Q694 239 699 236','C07456',1)
add('<radialGradient id="rose"><stop stop-color="#FF9981" stop-opacity=".48"/><stop offset="1" stop-color="#FF9981" stop-opacity="0"/></radialGradient>')
circle(708,250,39,'$rose')
for i in range(10):
    line(f'M{689+i*3} {249+R(-2,3)}l-3 5','EC9879',.85)
p('M687 336Q708 348 749 329Q704 351 687 336','FFFEEE')
line('M677 221Q690 226 699 224','FFF0C4',1.8)
circle(714,239,2,'FFFFF0')
circle(719,237,1,'FFFFE6')
# Crown and bangs
p('M926 280C968 221 1009 235 1023 173C989 212 1005 75 884 53Q824 4 720 49C649 69 623 126 643 184Q648 165 660 161Q637 209 605 224C650 225 733 136 739 104Q726 179 677 206Q732 191 767 127Q761 166 731 194Q778 178 788 143Q805 161 792 206L817 232Z','$flare',red,1.9)
p('M641 194Q565 110 716 55Q599 110 641 194M636 189C574 124 713 63 748 95C708 70 601 121 636 189','EF533D')
p('M662 148Q680 67 787 48Q680 82 662 148M664 193Q693 179 728 97Q720 147 664 193M788 75Q775 143 761 151Q806 122 788 75','FFD080')
p('M741 57Q787 10 909 61Q803 26 741 57M738 123Q729 180 682 206Q746 167 738 123','FFE4AC')
p('M837 66C1044 3 1089 146 1206 -6C1112 162 979 30 971 134Q951 171 915 160Z','$lock',red,1.6)
p('M833 60Q892 17 976 52C1068 90 1075 4 1149 23Q1064 25 1055 81Q1011 42 941 51Q878 28 833 60','$flare',red,.7)
p('M850 65Q904 40 982 71C954 60 895 86 948 145L987 206L896 234L831 158Z','$flare')
p('M721 56C732 90 660 112 639 224Q696 188 739 132Q721 187 675 204C754 186 774 94 733 60Q731 61 721 56','$lock')
p('M721 57C733 93 665 102 640 224Q688 190 719 138Q696 186 674 201Q757 155 727 61','$flare')
p('M711 82C657 121 664 181 574 217Q646 207 691 118Q716 85 711 82','$flare',red,1.1)
p('M695 100C657 147 643 197 583 214Q646 195 695 100','FFD298')
p('M715 87C683 135 697 203 615 243C663 215 669 196 682 159Q673 207 615 243Q694 220 699 137Z','$carmine')
p('M717 64Q738 118 669 187Q724 128 717 64','FFB875')
p('M784 67C774 173 722 259 742 317Q759 356 690 398C766 375 787 302 785 263Q803 302 753 372C818 327 846 223 812 155Z','$lock',red,1.8)
p('M781 130Q739 231 756 293Q774 356 690 398Q798 363 771 264Q755 221 781 130','$flare')
p('M797 113C822 203 700 276 772 389Q747 333 789 245Q829 158 797 113','$flare',red,1.2)
p('M792 173Q718 323 771 387Q737 319 792 173','FFAB67')
p('M791 175C789 235 673 331 728 379Q659 334 791 175','F06444')
p('M780 123Q740 220 701 200Q727 216 780 123','E45030')
p('M779 68Q875 65 911 198Q839 175 794 110Q815 177 809 193Q768 125 779 68','$flare')
p('M782 79Q827 153 869 158Q812 155 782 79M792 72Q822 107 855 116Q804 110 792 72','FFCB7D')
for path in ['M653 203Q707 160 722 99','M697 97Q671 140 654 180','M702 177Q749 143 733 71','M747 183Q781 143 779 97','M760 299Q745 236 778 161','M743 248Q750 209 766 193','M901 67Q971 113 1056 61']:
    line(path,'FFEDAB',1.15)
# Pleated concert mantle, collar and brass binding.
p('M863 299Q916 314 959 377L1129 471L1247 584L513 680Q582 542 656 483Q698 429 748 400Q843 365 863 299', '$blue',ink,2.4)
p('M872 288Q929 381 989 362L910 402L799 361Z','$silk',ink,2)
p('M859 306Q903 415 1068 373Q1007 432 866 405L954 457L739 438L835 358Z','$aqua',ink,2)
p('M779 360Q876 280 884 310Q824 383 893 421L787 435L739 412Q746 377 779 360Z','$blue',ink,1.8)
p('M752 395Q772 356 878 306L876 324Q801 345 752 395','$brass',ink,1)
p('M845 342Q833 370 855 399Q816 355 845 342',sea)
p('M732 405Q759 427 787 455L880 389Q842 467 772 479Q728 446 732 405','$brass',ink,1.6)
p('M719 386Q738 423 795 442L849 428Q810 458 764 464Q688 435 719 386','$silk',ink,1.7)
p('M751 426Q823 446 904 393Q991 465 1117 402Q1072 447 971 467L1052 500L1221 520L1200 619L744 639Q666 601 599 607Q612 497 751 426Z','$silk',ink,1.7)
p('M879 405Q989 489 1107 408Q976 465 904 397Z',navy)
p('M875 410Q951 500 1113 405Q1021 471 934 474L1004 509Q917 502 875 410','7299A4')
p('M748 445Q674 493 664 588Q666 525 747 477L776 486L802 441Z','85B0B9')
p('M592 584Q647 483 756 437L789 451Q687 521 663 590L630 616Z','$blue',ink,2.2)
p('M618 567Q650 496 761 441L777 450Q707 466 618 567','$brass',ink,1)
p('M656 572Q714 468 824 433L863 423L853 435Q728 473 669 582Z','$brass',ink,1.1)
p('M676 590Q809 380 934 425Q872 445 876 549L768 580L722 630Z','$blue',ink,2)
p('M692 575Q794 447 909 429Q834 468 857 569L823 597L795 549L763 581L733 559L702 599Z','$aqua',ink,1)
p('M695 566Q762 451 928 422L904 438Q787 454 695 566','$brass')
p('M833 492Q901 426 953 461Q1051 489 1224 441L1200 577L959 622L817 619Q865 560 833 492Z','$silk',ink,2)
p('M922 488Q1006 540 1177 495L1053 540L1178 545L994 566Z','B2D3D7')
p('M803 579Q788 450 955 447L961 461Q815 474 803 579','$brass',ink,1.7)
line('M657 525Q696 468 762 456M722 564Q799 472 886 451M728 576Q808 481 886 459','FFE4AC',1.25)
# Diadem and an ear trumpet inspired by the fittings of a string instrument.
p('M783 53C927 24 963 77 1032 50C989 96 911 79 883 180L861 171Q881 70 783 53','$blue',ink,2)
p('M788 54Q873 24 950 53Q853 45 846 80Z','$brass',ink,1.25)
p('M823 55Q943 63 1005 24Q947 119 887 133L869 162Q857 92 823 55','$silk',ink,2)
p('M840 61Q967 67 1005 24Q913 141 893 115Z',navy)
p('M856 66Q931 68 993 36Q948 77 916 84L924 71L881 84Z','$brass')
p('M779 49Q885 48 922 179L896 232L863 208Q904 128 779 49','$brass',ink,1.6)
p('M829 65Q885 89 911 178L899 184Q890 109 829 65',ink)
for i in range(7):
    group(f'translate(785 180) rotate({-46+i*7})')
    line('M108 0h8',pearl,1.8)
    end()
# Three articulated porcelain fins
for a, length in [(-34,185),(-14,223),(4,160)]:
    group(f'translate(880 214) rotate({a}) scale({length/200} 1)')
    p('M0 10Q11 -34 59 -38Q142 -30 200 -52Q158 3 82 10L47 33Z','$silk',ink,2)
    p('M8 3Q137 -3 197 -50Q147 7 47 17Z',navy)
    p('M22 -3L47 -26L82 -27L55 -13L144 -29L75 -4Z','$brass',ink,1)
    p('M75 -16L96 -19L76 -11L61 -9Z',sea)
    line('M35 10Q109 8 179 -36','FFCA77',1.4)
    end()
# Pendulum and engraved chain.
for a,b,c,d in [(798,252,711,463),(819,281,740,473),(864,251,758,463)]:
    line(f'M{a} {b}Q{c+99} {d-19} {c} {d}',ink,3.8)
    line(f'M{a} {b}Q{c+99} {d-19} {c} {d}','$brass',2)
for i in range(16):
    t=i/16
    circle(819+60*t-139*t*t,281+346*t-154*t*t,3.5,'$brass',ink,1)
group('translate(850 222) rotate(-23)')
for x0,y0,r,col,edge,w in [(0,0,81,'$blue',ink,3),(0,0,76,'$brass',ink,2),(0,0,68,'0F2639',ink,1),(0,0,57,'$silk',ink,2),(0,0,51,'$brass',ink,1),(0,0,46,'$blue',ink,2),(0,0,40,'$gem','ABCBD1',1),(0,0,30,'-','72FBEC',.9)]:
    circle(x0,y0,r,col,edge,w)
for i in range(54):
    group(f'rotate({i*360/54})')
    if i%9==0:
        circle(63,0,5,'$brass',ink,1)
        line('M61 0h4',ink,1)
    else:
        line('M60 0h5','FECC7D',1.25)
    end()
for a in (-1,1):
    group(f'scale({a} 1)')
    p('M2 -34L23 -9L32 -3L16 -3L15 -11L9 -16L10 -3L6 -3ZM2 34L22 7L31 2L15 2L15 10L9 16L10 2L6 2Z','FAF9CD')
    end()
p('M0 -44L4 0L0 44L-4 0Z',pearl)
line('M-65 -43Q-33 -91 24 -71','FFFAC8',2.2)
end()
group('translate(795 288) rotate(5)')
for a in (0,12,24):circle(0,a,5,'$brass',ink,1)
p('M0 30L15 68L0 105L-15 68Z','$brass',ink,1.5)
p('M0 42L9 68L0 92L-9 68Z','$gem',ink,1)
p('M0 45L0 85L-6 68Z','A3FFFF')
end()
# Fine braiding on the collar and strands lifting off the crown.
for j in range(16):
    t = j/16
    circle(692+204*t+13*t*t,575-256*t+110*t*t,1.9,'FFF5BD',navy,.6)
line('M649 606C755 405 920 438 1023 398M680 606C748 473 856 463 927 439','FFE9AA',1.5)
line('M605 202C610 62 735 24 847 55M647 226C712 183 771 89 727 63M642 229C716 188 764 97 725 64','F5794C',1.1)
line('M648 151Q670 56 767 44M798 39Q966 11 1090 101','FFCE83',1.35)
line('M747 392Q694 465 560 460Q456 456 439 500M735 395Q687 437 601 440C564 441 485 463 476 510','C73741',1.3)
line('M727 399C700 501 532 420 450 531','FC8B4F',1)
# A thin windswept foreground ribbon.
p('M946 221C1058 382 1111 125 1307 264C1097 159 1035 421 946 221','$flare',red,1.3)
p('M929 236C1016 384 1197 233 1294 370C1174 271 1000 432 929 236','$lock',red,1.5)
p('M914 263C965 440 1123 291 1218 413C1141 346 984 472 914 263','$flare',red,1.35)
p('M936 307Q971 380 1088 365Q984 393 936 307','FFDC79')
line('M927 260C1017 442 1223 256 1283 476M953 231C1067 385 1111 110 1335 292','FFE5A5',1.5)
end()
# A few petals carried on the same updraft.
for a,b,u,v in [(562,394,29,.68),(473,478,-27,.57),(514,439,-12,.27),(632,75,47,.42),(389,134,-27,.32),(552,199,-62,.24),(597,487,-40,.75),(1064,492,41,1.15),(720,36,-42,.36)]:
    group(f'translate({a} {b}) rotate({u}) scale({v})')
    p('M-19 6Q-10 -12 5 -10L5 -5L18 -12Q13 7 -19 6','$lock')
    p('M-19 6L5 -5L17 -10Q0 3 -19 6','FFBE70')
    end()
add('</svg>')
svg = out/'sheet.svg'
svg.write_text('\n'.join(art), encoding='utf-8')
chrome = Path(os.environ['ProgramFiles']) / 'Google/Chrome/Application/chrome.exe'
subprocess.run([chrome, '--headless', '--disable-gpu', '--no-first-run', '--disable-background-networking',
                '--no-default-browser-check', f'--user-data-dir={out / "profile"}', '--window-size=3360,1674',
                '--force-device-scale-factor=1', f'--screenshot={out / "sheet.png"}', svg.as_uri()], check=True, timeout=30)
im = Image.open(out / 'sheet.png').convert('RGB')
z = np.array(im).astype('float32')
rand = np.random.default_rng(42)
z += rand.normal(0, 3.2, (*z.shape[:2], 1))
z = z * .976 + 3
im = Image.fromarray(z.clip(0,255).astype('uint8')).resize((2240,1116),Image.Resampling.LANCZOS)
im.save(out/'Listener.jpg', quality=96, subsampling=0)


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
