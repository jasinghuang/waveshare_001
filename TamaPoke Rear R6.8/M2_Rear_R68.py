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
# The front ledge retains the lens and the continuous bore admits it from the rear.
# A short 45-degree lead-in keeps the face-down print within the outer fillet.
a=(c.Workplane('XZ').moveTo(23.80,0).lineTo(28.8,0).lineTo(29.414214,.614214)
 .threePointArc((29.847759,1.263060),(30,2.028428)).lineTo(30,21.2)
 .threePointArc((29.88284,21.48284),(29.6,21.6)).lineTo(25.06,21.6)
 .lineTo(25.06,1.20).lineTo(23.25,1.20).lineTo(23.25,.55)
 .close().revolve(360,(0,0),(0,1)))
angles=[146.36,-146.1]
button_z=10.74
shaft_radius=1.60
head_radius=2.60
head_shoulder=23.98
retract_shoulder=26.32
key_pocket_in=22.64
key_pocket_out=24.18
face=23.12
cap=31.10
bore=1.92
def axial(q,angle):
 return rotate(q.rotate((0,0,0),(0,1,0),90).translate((0,0,button_z)),angle)
def rotate(q,angle):return q.rotate((0,0,0),(0,0,1),angle)
# The screw length includes the head. Recesses set the clamping thickness at each joint.
def sink(x,y,z,start,r=1.26):
 return turn([(0,start),(r,start),(r,z-2.27+r),(2.27,z),(2.27,42),(0,42)]).translate((x,y,0))
a=a.cut(side(25.10,14.8,8.2,2.6,10.16)).cut(side(22,10.65,5.05,1.70,10.16))
# The deep shell counterbore lets each captive key retract behind the glass bore during assembly.
for angle in angles:
 a=a.cut(axial(turn([(0,21.6),(2.91,21.6),(2.91,retract_shoulder),(bore,retract_shoulder),
                     (bore,29.70),(2.32,30.10),(2.32,32),(0,32)]),angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.875,16.15,6,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(24.87,post_z,1.6).intersect(rect(54,43,12,3,0,3.65))
b=b.cut(rect(18,14,12,3,-11.28,22.15,.95)).cut(rect(18,14,12,3,11.28,22.15,.95))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
b=b.edges('|Z').fillet(.48)
# The blind pockets capture the tops of the key heads within the flat tray.
# Their short radial spans can bridge while the tray prints on its load-bearing face.
for angle in angles:
 width=key_pocket_out-key_pocket_in
 mid=(key_pocket_out+key_pocket_in)/2
 pocket=rect(width,4.70,post_z-.03,1.20,mid,0,.26)
 lead=(c.Workplane('XY',origin=(0,0,post_z-.02)).center(mid,0).rect(width+.28,4.44)
       .workplane(offset=.24).rect(width,4.44).loft(combine=True))
 # Clear the shaft under the outer land while retaining the top of the wider head.
 shaft_runout=rect(2.76,3.80,post_z-.04,.30,25.35,0,.16)
 b=b.cut(rotate(pocket.union(lead).union(shaft_runout),angle))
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
# The large flat end sits on the build plate. Only the two end edges are eased.
key=turn([(0,face),(head_radius-.09,face),(head_radius,face+.09),(head_radius,head_shoulder),
          (shaft_radius,head_shoulder),(shaft_radius,cap-.22),(1.38,cap),(0,cap)])
for name,part in [('01_Front',a),('02_GNSS',b),('05_PWR',key),('06_BOOT',key)]:
 part=part.clean()
 assert part.val().isValid() and len(part.solids().vals())==1
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 assert abs(step.val().Volume(1e-8)-part.val().Volume(1e-8)) < .001
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
