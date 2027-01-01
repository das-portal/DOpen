#!/bin/sh
set -eu
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT HUP INT TERM
printf aaa > "$dir/Alpha.lha"
printf '%s' '<datafile><machine name="A"><rom name="Alpha.lha" size="3" crc="f007732d"/><rom name="Beta_De_AGA_NTSC.lha" size="3" crc="00000000"/></machine></datafile>' > "$dir/good.dat"
printf '%s' '<datafile><machine><rom name="Broken.lha"/></machine></datafile>' > "$dir/bad.dat"
printf '%s' '<datafile><machine name="E"><rom name="Example_v1.2_1234.lha" size="3" crc="00000000"/><rom name="Example_v1.10_1234.lha" size="3" crc="00000000"/><rom name="Example_v1.10_AGA_1234.lha" size="3" crc="00000000"/><rom name="Only_v1.0.lha" size="3" crc="00000000"/></machine></datafile>' > "$dir/best.dat"
printf aaa > "$dir/Cleanup_v1.0_1234.lha"
printf aaa > "$dir/Cleanup_v2.0_1234.lha"
printf aaa > "$dir/Disk_v1.0_1Disk_1111.lha"
printf aaa > "$dir/Disk_v1.0_2Disk_2222.lha"
printf '%s' '<datafile><machine name="C"><rom name="Cleanup_v1.0_1234.lha" size="3" crc="f007732d"/><rom name="Cleanup_v2.0_1234.lha" size="3" crc="f007732d"/><rom name="Disk_v1.0_1Disk_1111.lha" size="3" crc="f007732d"/><rom name="Disk_v1.0_2Disk_2222.lha" size="3" crc="f007732d"/></machine></datafile>' > "$dir/cleanup.dat"
for c in 1 2 3 4; do
  if [ "$c" = 4 ]; then
    printf '%s' '<datafile><machine name="M"><rom name="Magazine1.lha" size="3" crc="00000000"/><rom name="Magazine2.lha" size="3" crc="00000000"/></machine></datafile>' > "$dir/category$c.dat"
  else
    printf '<datafile><machine name="C"><rom name="Category%s.lha" size="3" crc="00000000"/></machine></datafile>' "$c" > "$dir/category$c.dat"
  fi
done
timeout 100s xvfb-run -a -s "-screen 0 ${WHDGET_SCREEN:-1280x720x24}" dbus-run-session -- env G_DEBUG=fatal-criticals XDG_CACHE_HOME="$dir/cache" XDG_CONFIG_HOME="$dir/config" WHDGET_GUI_TEST="$dir" "${WHDGET_GUI_BINARY:-./whdget-gtk}"

# Dot visual qualification only: no application source changes or network access.
# The existing workflow uploads dist/* after the installed-binary test.
if [ -n "${WHDGET_GUI_BINARY:-}" ]; then
  root="$dir/visual"
  mkdir -p "$root/collection/.whdget" "$root/start-config" "$root/populated-config/whdget" "$root/cache-start" "$root/cache-populated" dist
  cat > "$root/build_fixture.c" <<'VISUAL_C'
#include "core.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>
int main(int argc,char **argv){
  assert(argc==3);Catalogue c={0};char path[4096];
  for(unsigned i=0;i<5;i++){snprintf(path,sizeof path,"%s/category%u.dat",argv[1],i);assert(core_load_category(&c,path,i,NULL)==0);}
  assert(core_scan(&c,argv[2],NULL)==0);
  snprintf(path,sizeof path,"%s/.whdget/inventory-v1.xml",argv[2]);assert(core_snapshot_save(&c,path)==0);
  core_clear(&c);return 0;
}
VISUAL_C
  python3 - "$root" <<'VISUAL_FIXTURE'
import sys, pathlib, zlib, xml.etree.ElementTree as ET
p=pathlib.Path(sys.argv[1])
cats=[
("Games",["AmberVoyage","AsteroidRally","BlazingComet","ClockworkCastle","CrystalRuins","DistantSkies","EmeraldQuest","ForestRunner","GalacticHorizon","HarbourMystery","Icebound","JungleJourney","LunarStation","MidnightDriver","NovaRacer","OceanQuest","PixelPilot","QuantumRace","RiverRaiders","Starlight","TimeVoyager","ValleyQuest","WinterFlight","Zenith"]),
("Demos",["BlueOrbit","CopperDream","DigitalSun","ElectricSky","FractalWaves","GlowVector"]),
("Beta Games",["AmberVoyageBeta","NovaRacerPrototype","RiverRaidersPreview"]),
("Beta Demos",["BlueOrbitPreview","CopperDreamBeta","VectorDraft"]),
("Magazines",["DemoSceneMonthly01","DemoSceneMonthly02","DiskJournal01","DiskJournal02","RetroReview01","RetroReview02"])]
for cat,(folder,names) in enumerate(cats):
  doc=ET.Element("datafile")
  for i,n in enumerate(names):
    tag=["_PAL","_NTSC","_EnFr","_AGA","_De","_PAL_NTSC"][i%6]
    name=n+"_v1.0"+tag+".lha"
    data=(f"SYNTHETIC FIXTURE {cat} {i}\n".encode()*4096)[:(i+1)*4096]
    m=ET.SubElement(doc,"machine",name=n)
    ET.SubElement(m,"rom",name=name,size=str(len(data)),crc=f"{zlib.crc32(data)&0xffffffff:08x}")
    if i%5!=0:
      dest=p/"collection"/folder/name;dest.parent.mkdir(exist_ok=True)
      dest.write_bytes(data if i%7!=0 else b"dummy damaged file")
  ET.ElementTree(doc).write(p/f"category{cat}.dat",encoding="utf-8",xml_declaration=True)
(p/"populated-config/whdget/settings.ini").write_text("[Collection]\ndestination="+str(p/"collection")+"\nsetup_done=true\n[View]\nexclusions=0\nbest_version=false\n[Hardware]\nchosen=false\n")
VISUAL_FIXTURE
  cc -Isrc $(pkg-config --cflags libxml-2.0 libarchive zlib) src/core.c "$root/build_fixture.c" -o "$root/build_fixture" $(pkg-config --libs libxml-2.0 libarchive zlib)
  "$root/build_fixture" "$root" "$root/collection"
  cat > "$root/capture.py" <<'VISUAL_PY'
import ctypes as C, os, pathlib, struct, subprocess, sys, time, zlib
mode,root,binary,out=sys.argv[1:]
root=pathlib.Path(root)
env=os.environ.copy()
env["XDG_CONFIG_HOME"]=str(root/("start-config" if mode=="start" else "populated-config"))
env["XDG_CACHE_HOME"]=str(root/("cache-start" if mode=="start" else "cache-populated"))
env["WHDGET_SCREEN"]="1280x720x24" if mode=="start" or "720" in out else "1920x1080x24"
env.pop("WHDGET_GUI_TEST",None)
env["GSK_RENDERER"]="cairo"
p=subprocess.Popen([binary],env=env)
try:
    time.sleep(2.4)
    if p.poll() is not None: raise RuntimeError("GTK executable exited before capture")
    x=C.CDLL("libX11.so.6")
    x.XOpenDisplay.argtypes=[C.c_char_p];x.XOpenDisplay.restype=C.c_void_p
    d=x.XOpenDisplay(None)
    if not d: raise RuntimeError("No X display")
    x.XDefaultScreen.argtypes=[C.c_void_p];x.XDefaultScreen.restype=C.c_int
    s=x.XDefaultScreen(d)
    x.XRootWindow.argtypes=[C.c_void_p,C.c_int];x.XRootWindow.restype=C.c_ulong
    x.XDisplayWidth.argtypes=[C.c_void_p,C.c_int];x.XDisplayWidth.restype=C.c_int
    x.XDisplayHeight.argtypes=[C.c_void_p,C.c_int];x.XDisplayHeight.restype=C.c_int
    w,h=x.XDisplayWidth(d,s),x.XDisplayHeight(d,s)
    class XImage(C.Structure):
        _fields_=[("width",C.c_int),("height",C.c_int),("xoffset",C.c_int),("format",C.c_int),("data",C.c_void_p),("byte_order",C.c_int),("bitmap_unit",C.c_int),("bitmap_bit_order",C.c_int),("bitmap_pad",C.c_int),("depth",C.c_int),("bytes_per_line",C.c_int),("bits_per_pixel",C.c_int),("red_mask",C.c_ulong),("green_mask",C.c_ulong),("blue_mask",C.c_ulong)]
    x.XGetImage.argtypes=[C.c_void_p,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_ulong,C.c_int];x.XGetImage.restype=C.POINTER(XImage)
    img=x.XGetImage(d,x.XRootWindow(d,s),0,0,w,h,C.c_ulong(-1).value,2)
    if not img: raise RuntimeError("XGetImage failed")
    im=img.contents
    assert im.bits_per_pixel==32 and im.byte_order==0 and (im.red_mask,im.green_mask,im.blue_mask)==(0xff0000,0xff00,0xff)
    raw=C.string_at(im.data,im.bytes_per_line*h)
    rows=[]
    for y in range(h):
        scan=raw[y*im.bytes_per_line:y*im.bytes_per_line+w*4]
        rgb=bytearray(w*3);rgb[0::3]=scan[2::4];rgb[1::3]=scan[1::4];rgb[2::3]=scan[0::4]
        rows.append(b"\0"+rgb)
    assert len(set(raw))>30,"Blank display"
    def chunk(t,b): return struct.pack(">I",len(b))+t+b+struct.pack(">I",zlib.crc32(t+b)&0xffffffff)
    png=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(b"".join(rows),6))+chunk(b"IEND",b"")
    pathlib.Path(out).write_bytes(png);print(f"Real GTK screenshot: {out} {w}x{h}")
finally:
    p.terminate()
    try:p.wait(timeout=5)
    except subprocess.TimeoutExpired:p.kill();p.wait()
VISUAL_PY
  xvfb-run -a -s "-screen 0 1280x720x24" dbus-run-session -- python3 "$root/capture.py" start "$root" "$WHDGET_GUI_BINARY" dist/WHDGet-0.6.0-first-run.png
  xvfb-run -a -s "-screen 0 1280x720x24" dbus-run-session -- python3 "$root/capture.py" populated "$root" "$WHDGET_GUI_BINARY" dist/WHDGet-0.6.0-dashboard-720.png
  xvfb-run -a -s "-screen 0 1920x1080x24" dbus-run-session -- python3 "$root/capture.py" populated "$root" "$WHDGET_GUI_BINARY" dist/WHDGet-0.6.0-dashboard.png
fi

