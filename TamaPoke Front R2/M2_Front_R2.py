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
# Both 45 degree faces are referenced to the PCB standoff plane, in millimetres.
post_z = 12.49
land_start = 23.55
land_end = 24.49
stop_gap = 0.20
shell_inner, shell_rear = 23.48, 24.82
shoulder = post_z - stop_gap - (land_start - shell_inner)
seat_top = post_z + 4.0
# The glass seats from the front. The rear taper supports the retainer and prints from the waist up.
a=(c.Workplane('XZ').moveTo(25.42,0).lineTo(28,0)
 .threePointArc((29.414214,.585786),(30,2)).lineTo(30,21.2)
 .threePointArc((29.88284,21.48284),(29.6,21.6)).lineTo(24.82,21.6)
 .lineTo(shell_rear,shoulder+shell_rear-shell_inner)
 .lineTo(shell_inner,shoulder).lineTo(shell_inner,3.39)
 .lineTo(24.82,3.39).lineTo(24.82,.60)
 .threePointArc((24.995736,.175736),(25.42,0)).close().revolve(360,(0,0),(0,1)))
# Clear the projecting USB socket throughout insertion and the two FPC folds.
a=a.cut(rect(5.12,11.0,2.8,10.45,21.98,0,.45))
for side_y in (-1,1):
 a=a.cut(rect(15.6,4.8,2.8,3.15,0,22.25*side_y,.55).intersect(disc(24.82,2,5)))
angles=[146.36,-146.1]
button_z=13.20
button_radius=2.80
flange=3.80
face=23.10
seat=25.10
cap=30.95
running_gap=.26
bore=button_radius+running_gap
def axial(q,angle):
 return rotate(q.rotate((0,0,0),(0,1,0),90).translate((0,0,button_z)),angle)
def rotate(q,angle):return q.rotate((0,0,0),(0,0,1),angle)
# The screw length includes the head. Recesses set the clamping thickness at each joint.
def sink(x,y,z,start,r=1.26):
 return turn([(0,start),(r,start),(r,z-2.27+r),(2.27,z),(2.27,42),(0,42)]).translate((x,y,0))
a=a.cut(side(25.42,14.8,8.2,2.6,10.16)).cut(side(22,10.2,4.65,1.65,10.16))
# The inner flange bears on a flat annulus in the shell. No clip or separate spring.
for angle in angles:
 a=a.cut(axial(turn([(0,20),(flange+.38,20),(flange+.38,seat),(bore,seat),
  (bore,29.42),(bore+.65,30.07),(bore+.65,32),(0,32)]),angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.875,16.15,6,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(land_start,post_z,1.6)
for sign in (-1,1):b=b.cut(rect(14,14,12,3,sign*9.28,22.15,.6))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
b=b.edges('|Z').fillet(.38)
# The bevels spread contact along three arcs and grow by one layer height per layer.
outer_limit=turn([(0,post_z),(land_start,post_z),
 (land_end,post_z+land_end-land_start),(land_end,post_z+1.6),(0,post_z+1.6)])
for angle in (43,180,-43):
 tab=rect(5.4,9.6,post_z,1.60,22.45,0,1.1)
 b=b.union(rotate(tab,angle))
b=b.intersect(outer_limit)
# Leave space behind both buttons through the full operating stroke.
for angle in angles:
 b=b.cut(rotate(rect(6.5,9.6,12,3,25.60,0,.80),angle))
for x,y in lcd:
 # Leave a full perimeter around the seat while clearing the BOOT flange.
 b=b.union(disc(2.80,post_z,seat_top-post_z,x,y)).cut(sink(x,y,seat_top,11,1.29))
# The back of the carrier is the flat build surface. All five feet grow from this web.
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
# Both plungers stand on the broad flat contact face. Only the two outer rims are eased.
key=turn([(0,face),(flange-.14,face),(flange,face+.14),(flange,seat),
 (button_radius,seat),(button_radius,cap-.36),(button_radius-.36,cap),(0,cap)])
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
for name,part in [('01_Front',a),('02_GNSS',b),('03_Carrier',k),('04_Back',d),('05_PWR',key),('06_BOOT',key)]:
 part=part.clean()
 assert part.val().isValid() and len(part.solids().vals())==1
 if name.startswith(('01','03','04')):
  part=part.rotate((0,0,0),(0,1,0),180)
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 assert abs(step.val().Volume(1e-8)-part.val().Volume(1e-8)) < .001
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
