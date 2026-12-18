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
case=[(26.51*cos(radians(a)),26.51*sin(radians(a))) for a in (54,184,294)]
rear=[(-19.6,0),(19.6,0)]
# Front ring prints on the continuous annulus. All internal sections open towards the build direction.
# A tangent 45 degree lead protects the first layers of the R2 roll.
a=(c.Workplane('XZ').moveTo(23.42,0).lineTo(28.7,0).lineTo(29.414214,.714214)
 .threePointArc((29.847759,1.36306),(30,2.128428)).lineTo(30,21.2)
 .threePointArc((29.88284,21.48284),(29.6,21.6)).lineTo(24.82,21.6)
 .lineTo(24.82,1.89).lineTo(22.65,1.89).lineTo(22.65,1.101371)
 .threePointArc((22.710896,.795224),(22.884315,.535685)).close().revolve(360,(0,0),(0,1)))
keys=[(146.36,23.075,30.9),(-146.1,23.00,30.45)]
def rotate(q,angle):return q.rotate((0,0,0),(0,0,1),angle)
# The screw length includes the head. Recesses set the clamping thickness at each joint.
def sink(x,y,z,start,r=1.26):
 return turn([(0,start),(r,start),(r,z-2.27+r),(2.27,z),(2.27,42),(0,42)]).translate((x,y,0))
a=a.cut(side(25.42,14.8,8.2,2.6,10.16)).cut(side(22,10.2,4.65,1.65,10.16))
for angle,tip,cap in keys:
 a=a.cut(side(21,6.1,18,2.05,16.15,angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.875,16.15,6,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(23.55,12.49,1.6)
for sign in (-1,1):b=b.cut(rect(14,14,12,3,sign*9.28,22.15,.6))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
b=b.edges('|Z').fillet(.38)
# A relief at each switch lets the lever slide in after the GNSS shelf is installed.
for angle,tip,cap in keys:
 b=b.cut(rotate(rect(6.4,7.5,12,3,25.15,0,1),angle))
for x,y in lcd:
 b=b.union(disc(2.65,13.94,2.36,x,y)).cut(sink(x,y,16.3,11,1.29))
# The back of the carrier is the flat build surface. The legs and both switch arms grow from this web.
k=turn([(0,26),(23.72,26),(23.72,21.6),(29.35,21.6),(29.35,27.6),(0,27.6)])
for x,y in case:k=k.cut(sink(x,y,24.65,21))
for x,y in lcd:k=k.union(disc(2.2,17.05,9.15,x,y))
for x,y in rear:k=k.union(disc(2.92,20.6,5.6,x,y)).cut(disc(.875,22.25,6,x,y))
# Open corners allow the speaker leads to exit without trapping the cone.
locator=rect(35.4,25.4,23.8,2.4,0,0,4.7).cut(rect(32.5,22.5,23,5,0,0,3.25))
locator=locator.cut(rect(28,35,23,6,0,0,1)).cut(rect(42,11,23,6,0,0,1))
locator=locator.cut(rect(9,12,23,6,-16,11,1))
k=k.union(locator)
k=k.cut(rect(11.6,7.9,20,9,8.2,18.35,2.2)).cut(rect(16,5.9,20,9,1,-20.4,2.2))
# Upright cantilevers print from the carrier. The switch pads grow at 45 degrees.
for angle,tip,cap in keys:
 key=(c.Workplane('XZ').moveTo(25.91,22.3).lineTo(28.91,22.3).lineTo(28.91,21.6)
  .threePointArc((28.2736,21.3364),(28.01,20.7)).lineTo(28.01,14.05)
  .lineTo(cap,14.05-(cap-28.01)*1.05).lineTo(cap,9.32)
  .threePointArc((cap-.293,8.613),(cap-1,8.32)).lineTo(25.2,8.32)
  .lineTo(tip,9.47).lineTo(tip,10.44).lineTo(26.81,10.44+(26.81-tip)*1.03)
  .lineTo(26.81,20.7).threePointArc((26.5464,21.3364),(25.91,21.6))
  .close().extrude(2.55,both=True))
 key=key.edges('not |Y').fillet(.36)
 if angle>0:
  key=key.cut(c.Workplane('YZ',origin=(cap-.50,0,10.20)).circle(.81).extrude(1.1))
 k=k.union(rotate(key,angle))
# The tool well in each rear post permits short screws without moving the Qi module.
d=(c.Workplane('XZ').moveTo(0,38.9).lineTo(26.15,38.9).lineTo(26.15,27.6)
 .lineTo(29.6,27.6).threePointArc((29.88284,27.71716),(30,28)).lineTo(30,38.671573)
 .threePointArc((29.847759,39.43694),(29.414214,40.085786))
 .lineTo(29,40.5).lineTo(0,40.5).close().revolve(360,(0,0),(0,1)))
for x,y in rear:
 d=d.union(disc(3.34,27.6,11.5,x,y)).cut(sink(x,y,30.65,27))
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
