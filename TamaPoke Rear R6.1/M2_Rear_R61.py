import cadquery as c
from pathlib import Path
from math import *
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
case=[(26.51*cos(radians(a)),26.51*sin(radians(a))) for a in (54,196,294)]
rear=[(-19.6,0),(19.6,0)]
# Z increases from the display towards the rear cover. The keyed stack bypasses the glass.
post_z = 12.49
seat_top = post_z + 4.0
# The ends of the three arcs locate the tray in rotation. The shelf is outside the glass bore.
arcs = [(21,46,21.4),(160,188,19.9),(-56,-27,21.65)]
end_clearance_deg = .32
rim_radius = 27.00
rim_thickness = 2.80
slot_floor = post_z
mount_angles = [34,174,degrees(atan2(-14.7,13.75))]
mount = [(26.82*cos(radians(t)),26.82*sin(radians(t))) for t in mount_angles]
def arc_segment(r0,r1,lo,hi,z,h,corner):
 def point(r,deg):
  return (r*cos(radians(deg)),r*sin(radians(deg)))
 mid=(lo+hi)/2
 q=(c.Workplane('XY',origin=(0,0,z)).moveTo(*point(r0,lo)).lineTo(*point(r1,lo))
  .threePointArc(point(r1,mid),point(r1,hi)).lineTo(*point(r0,hi))
  .threePointArc(point(r0,mid),point(r0,lo)).close().extrude(h))
 return q.edges('|Z').fillet(corner)
# The continuous bore clears the glass in rear entry and permits rotation for key insertion.
# A short 45-degree lead-in keeps the face-down print within the outer fillet.
a=(c.Workplane('XZ').moveTo(23.80,0).lineTo(28.8,0).lineTo(29.414214,.614214)
 .threePointArc((29.847759,1.263060),(30,2.028428)).lineTo(30,21.2)
 .threePointArc((29.88284,21.48284),(29.6,21.6)).lineTo(25.06,21.6)
 .lineTo(25.06,1.20).lineTo(23.25,1.20).lineTo(23.25,.55)
 .close().revolve(360,(0,0),(0,1)))
angles=[146.36,-146.1]
button_z=9.89
button_radius=2.80
flange=3.55
face=23.12
flange_face=24.87
seat=29.00
cap=30.70
running_gap=.26
bore=button_radius+running_gap
def axial(q,angle):
 return rotate(q.rotate((0,0,0),(0,1,0),90).translate((0,0,button_z)),angle)
def rotate(q,angle):return q.rotate((0,0,0),(0,0,1),angle)
# The screw length includes the head. Recesses set the clamping thickness at each joint.
def sink(x,y,z,start,r=1.26):
 return turn([(0,start),(r,start),(r,z-2.27+r),(2.27,z),(2.27,42),(0,42)]).translate((x,y,0))
a=a.cut(side(25.10,14.8,8.2,2.6,10.16)).cut(side(22,10.65,5.05,1.70,10.16))
# The inner flange bears on a flat annulus in the shell. No clip or separate spring.
for angle in angles:
 a=a.cut(axial(turn([(0,21.6),(flange+.38,21.6),(flange+.38,seat),(bore,seat),
  (bore,29.42),(bore+.65,30.07),(bore+.65,32),(0,32)]),angle))
# A blind internal channel lets the cap slide in from the rear, clear of the PCB.
for angle in angles:
 channel=rect(9.7,7.9,6.07,16.2,24.44,0,.45).intersect(disc(29.22,6.0,17))
 a=a.cut(rotate(channel,angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.875,16.15,6,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(24.10,post_z,1.6).intersect(rect(54,43,12,3,0,3.65))
b=b.cut(rect(18,14,12,3,-11.28,22.15,.95)).cut(rect(18,14,12,3,11.28,22.15,.95))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
# Round the ends of the switch recesses before adding the full-depth arcs.
for angle in angles:
 b=b.cut(rotate(rect(6.5,9.6,12,3,25.60,0,.80),angle))
b=b.edges('|Z').fillet(.48)
# A flat tongue arrests the wider flange after actuation and leaves the narrow nose free.
for angle in angles:
 b=b.union(rotate(rect(4.16,4.4,post_z,1.6,22.30,0,.40),angle))
# Broad bearing surfaces run down to the build plate, with no unsupported ears.
for (lo,hi,inner),t,(x,y) in zip(arcs,mount_angles,mount):
 pocket=arc_segment(23.7,rim_radius+.14,lo-end_clearance_deg,hi+end_clearance_deg,slot_floor,10,.70)
 # Only the screw wells need extra radial clearance.
 well=rotate(disc(3.95,slot_floor,10,25.15),t)
 a=a.cut(pocket.union(well)).cut(disc(.875,slot_floor-4.85,5.3,x,y))
 rim=arc_segment(inner,rim_radius,lo,hi,post_z,rim_thickness,1.00)
 rim=rim.union(rotate(disc(3.65,post_z,rim_thickness,25.15),t))
 # Shallow 90-degree seats keep material around the outer rim. The heads clear the midframe.
 b=b.union(rim.cut(sink(x,y,post_z+rim_thickness+.57,11,1.23)))
for x,y in lcd:
 # Leave a full perimeter around the seat while clearing the BOOT flange.
 b=b.union(disc(2.80,post_z,seat_top-post_z,x,y)).cut(sink(x,y,seat_top,11,1.15))
# The frame fastens to the shell independently of the tray.
k=turn([(0,26),(23.72,26),(23.72,21.6),(29.35,21.6),(29.35,27.6),(0,27.6)])
for x,y in case:k=k.cut(sink(x,y,24.65,21))
for x,y in rear:k=k.union(disc(2.92,20.6,5.6,x,y)).cut(disc(.875,22.25,6,x,y))
# Open corners allow the speaker leads to exit without trapping the cone.
locator=rect(35.4,25.4,22.5,3.5,0,0,4.7).cut(rect(32.0,22.0,22,4.1,0,0,3.0))
locator=locator.cut(rect(28,35,22,6,0,0,1)).cut(rect(42,11,22,6,0,0,1))
locator=locator.cut(rect(9,12,22,6,-16,11,1))
k=k.union(locator)
k=k.cut(rect(11.6,7.9,20,9,8.2,18.35,2.2)).cut(rect(16,5.9,20,9,1,-20.4,2.2))
# A circular contact stays aligned throughout rotation in the round guide.
key = turn([(0,face),(1.04,face),(1.13,face+.09),(1.13,flange_face),
            (flange-.14,flange_face),(flange,flange_face+.14),(flange,28.555),
            (button_radius,29.305),(button_radius,cap-.36),(button_radius-.36,cap),(0,cap)])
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
 if name.startswith(('03','04','05','06')):
  part=part.rotate((0,0,0),(0,1,0),180)
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 assert abs(step.val().Volume(1e-8)-part.val().Volume(1e-8)) < .001
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
