import cadquery as c
from pathlib import Path
from math import sin,cos,radians
out=Path(__file__).resolve().parent/'Rebuilt'
for n in ('STEP','STL'):(out/n).mkdir(parents=True,exist_ok=True)
def disc(r,z,h,x=0,y=0):
 return c.Workplane('XY',origin=(x,y,z)).circle(r).extrude(h)
def rect(w,d,z,h,x=0,y=0,r=.5):
 q=c.Workplane('XY',origin=(x,y,z)).rect(w,d).extrude(h)
 return q.edges('|Z').fillet(r) if r else q
def side(x,w,h,r,z,ang=0):
 return c.Workplane('YZ',origin=(x,0,z)).rect(w,h).extrude(33-x).edges('|X').fillet(r).rotate((0,0,0),(0,0,1),ang)
def turn(pts):
 return c.Workplane('XZ').polyline(pts).close().revolve(360,(0,0),(0,1))
lcd=[(-13.75,-14.7),(13.75,-14.7),(0,20.5)]
case=[(26.95*cos(radians(a)),26.95*sin(radians(a))) for a in (54,184,294)]
rear=[(-19.6,0),(19.6,0)]
# Front ring prints on the continuous annulus. All internal sections open towards the build direction.
a=c.Workplane('XZ').moveTo(23.6,0).lineTo(26.9,0).lineTo(29.1,2.2).threePointArc((29.7657,3.2),(30,4.373)).lineTo(30,20.95).lineTo(29.35,21.6).lineTo(24.82,21.6).lineTo(24.82,1.89).lineTo(22.65,1.89).lineTo(22.65,.95).close().revolve(360,(0,0),(0,1))
a=a.cut(side(25.42,14.8,8.2,2.6,10.16)).cut(side(22,10.2,4.65,1.65,10.16))
for angle in (146.36,-145.5):
 a=a.cut(side(20,4.6,4.6,2.28,9.89,angle)).cut(side(26,8.4,6.8,3.36,9.89,angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.91,13.2,9,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(23.55,12.49,1.6)
for sign in (-1,1):b=b.cut(rect(14,14,12,3,sign*9.28,22.15,.6))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
b=b.edges('|Z').fillet(.38)
for j,(x,y) in enumerate(lcd):
 q=c.Workplane('XY',origin=(x,y,12))
 b=b.cut((q.circle(1.28) if j==2 else q.slot2D(3.25,2.55,90)).extrude(3))
# The back of the carrier is the flat build surface. All five feet grow from this web.
k=turn([(0,26),(25.1,26),(25.1,21.6),(29.15,21.6),(29.15,27.6),(0,27.6)])
for x,y in case:k=k.cut(disc(1.31,21,8,x,y))
for x,y in lcd:k=k.union(disc(2.18,16.1,10.1,x,y))
for x,y in rear:k=k.union(disc(2.92,20.6,5.6,x,y)).cut(disc(.91,21.15,7,x,y))
# Open corners allow the speaker leads to exit without trapping the cone.
locator=rect(35.4,25.4,23.8,2.4,0,0,4.7).cut(rect(32.5,22.5,23,5,0,0,3.25))
locator=locator.cut(rect(28,35,23,6,0,0,1)).cut(rect(42,11,23,6,0,0,1))
locator=locator.cut(rect(9,12,23,6,-16,11,1))
k=k.union(locator)
k=k.cut(rect(11.6,7.9,20,9,8.2,18.35,2.2)).cut(rect(16,5.9,24.8,4,1,-20.4,2.2))
# Cut a blind seat on the inside of the cover for each carrier screw head.
d=turn([(0,38.9),(26.15,38.9),(26.15,27.6),(29.35,27.6),(30,28.25),(30,38.25),(28.15,40.5),(0,40.5)])
for x,y in case:d=d.cut(disc(2.19,27,2.75,x,y))
for x,y in rear:
 d=d.union(disc(2.9,27.6,11.5,x,y)).cut(disc(1.32,27,15,x,y))
 d=d.cut(c.Workplane('XZ').polyline([(0,39.22),(1.31,39.22),(2.59,40.5),(2.59,41),(0,41)]).close().revolve(360,(0,0),(0,1)).translate((x,y,0)))
for s in (-1,1):
 # Low fences reference the ferrite, separate ledges bond to the two short ends of the Qi board.
 d=d.union(rect(1.75,11.8,37.45,1.65,15.97*s,-10,.4)).union(rect(1.4,9,36.3,2.8,18.2*s,-10,.45))
 d=d.union(rect(1.65,11,37.55,1.55,s*15.98,10,.55))
 for x in (-7,7):d=d.union(rect(6,1.4,37.55,1.55,x,s*21.95,.45))

for name,part in [('01_Front',a),('02_GNSS',b),('03_Carrier',k),('04_Back',d)]:
 part=part.clean()
 assert part.val().isValid() and len(part.solids().vals())==1
 if name.startswith(('03','04')):
  part=part.rotate((0,0,0),(0,1,0),180)
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
