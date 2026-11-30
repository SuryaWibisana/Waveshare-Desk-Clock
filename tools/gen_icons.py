from PIL import Image, ImageDraw, ImageFilter
import math
SS=4  # supersample
SUN=(255,196,40,255); MOON=(225,230,245,255); CLOUD=(220,226,235,255); DCLOUD=(150,158,172,255)
RAIN=(80,160,255,255); SNOW=(235,245,255,255); BOLT=(255,214,40,255); FOG=(175,182,195,255)

def canvas(n): return Image.new("RGBA",(n*SS,n*SS),(0,0,0,0))
def sun(d,cx,cy,r,s):
    for i in range(8):
        a=i*math.pi/4
        x0,y0=cx+math.cos(a)*r*1.35,cy+math.sin(a)*r*1.35
        x1,y1=cx+math.cos(a)*r*1.8,cy+math.sin(a)*r*1.8
        d.line([x0,y0,x1,y1],fill=SUN,width=int(r*0.22))
    d.ellipse([cx-r,cy-r,cx+r,cy+r],fill=SUN)
def moon(img,cx,cy,r):
    m=Image.new("L",img.size,0); md=ImageDraw.Draw(m)
    md.ellipse([cx-r,cy-r,cx+r,cy+r],fill=255)
    md.ellipse([cx-r*0.35,cy-r*1.15,cx+r*1.55,cy+r*0.75],fill=0)
    img.paste(Image.new("RGBA",img.size,MOON),(0,0),m)
def cloud(d,x,y,w,col):
    h=w*0.55
    d.ellipse([x+w*0.05,y+h*0.35,x+w*0.45,y+h],fill=col)
    d.ellipse([x+w*0.22,y,x+w*0.72,y+h*0.9],fill=col)
    d.ellipse([x+w*0.55,y+h*0.3,x+w*0.98,y+h],fill=col)
    d.rectangle([x+w*0.25,y+h*0.6,x+w*0.78,y+h],fill=col)
def make(kind,n):
    img=canvas(n); d=ImageDraw.Draw(img); N=n*SS
    if kind=="sun": sun(d,N/2,N/2,N*0.2,SS)
    elif kind=="moon": moon(img,N/2,N/2,N*0.3)
    elif kind in("partly","partly_night"):
        if kind=="partly": sun(d,N*0.36,N*0.36,N*0.15,SS)
        else: moon(img,N*0.38,N*0.34,N*0.22); d=ImageDraw.Draw(img)
        cloud(d,N*0.18,N*0.4,N*0.78,CLOUD)
    elif kind=="cloud":
        cloud(d,N*0.02,N*0.18,N*0.6,DCLOUD); cloud(d,N*0.18,N*0.32,N*0.8,CLOUD)
    elif kind=="fog":
        cloud(d,N*0.12,N*0.1,N*0.76,DCLOUD)
        for i,yy in enumerate((0.62,0.75,0.88)):
            x0=N*(0.12 if i%2==0 else 0.22); d.rounded_rectangle([x0,N*yy,x0+N*0.66,N*yy+N*0.06],radius=N*0.03,fill=FOG)
    elif kind in("rain","snow","storm"):
        cloud(d,N*0.1,N*0.08,N*0.8,DCLOUD if kind=="storm" else CLOUD)
        if kind=="rain":
            for x in (0.3,0.5,0.7):
                d.line([N*x,N*0.64,N*(x-0.07),N*0.88],fill=RAIN,width=int(N*0.065))
        elif kind=="snow":
            for x,y in ((0.3,0.7),(0.5,0.84),(0.7,0.7)):
                r=N*0.065; d.ellipse([N*x-r,N*y-r,N*x+r,N*y+r],fill=SNOW)
        else:
            d.polygon([(N*0.52,N*0.55),(N*0.36,N*0.78),(N*0.5,N*0.78),(N*0.42,N*0.98),(N*0.66,N*0.7),(N*0.52,N*0.7),(N*0.6,N*0.55)],fill=BOLT)
    return img.resize((n,n),Image.LANCZOS)

kinds=["sun","moon","partly","partly_night","cloud","fog","rain","snow","storm"]
out=['#include "lvgl.h"','/* Generated weather icons, ARGB8888 */','']
sheet=Image.new("RGBA",(len(kinds)*90,130),(20,20,24,255))
for size in (80,32):
    for i,k in enumerate(kinds):
        im=make(k,size); px=im.load(); data=[]
        for y in range(size):
            for x in range(size):
                r,g,b,a=px[x,y]; data+= [b,g,r,a]
        nm=f"wx_{k}_{size}"
        out.append(f"static const uint8_t {nm}_map[] = {{")
        for j in range(0,len(data),32): out.append("  "+",".join(str(v) for v in data[j:j+32])+",")
        out.append("};")
        out.append(f"const lv_image_dsc_t {nm} = {{\n  .header.magic = LV_IMAGE_HEADER_MAGIC,\n  .header.cf = LV_COLOR_FORMAT_ARGB8888,\n  .header.w = {size},\n  .header.h = {size},\n  .header.stride = {size*4},\n  .data_size = sizeof({nm}_map),\n  .data = {nm}_map,\n}};\n")
        sheet.alpha_composite(im,(i*90+5,5 if size==80 else 92))
open("/home/claude/icons/weather_icons.c","w").write("\n".join(out))
sheet.save("/home/claude/icons/preview.png")
