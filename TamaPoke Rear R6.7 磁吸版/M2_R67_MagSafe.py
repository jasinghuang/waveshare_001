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
button_z=10.62
head_radius=2.45
face=23.12
cap=31.10
bore=2.50
cap_radius=2.24
retaining_radius=2.82
usb_center=10.16
# Keep two extrusion widths at the floor without touching the back-load path.
usb_recess_start=25.98
def axial(q,angle):
 return rotate(q.rotate((0,0,0),(0,1,0),90).translate((0,0,button_z)),angle)
def rotate(q,angle):return q.rotate((0,0,0),(0,0,1),angle)
# The screw length includes the head. Recesses set the clamping thickness at each joint.
def sink(x,y,z,start,r=1.26):
 return turn([(0,start),(r,start),(r,z-2.27+r),(2.27,z),(2.27,42),(0,42)]).translate((x,y,0))
# The connector and finger recess share a centerline, leaving a uniform shelf around the pill.
usb_mouth=side(usb_recess_start,13.80,7.20,2.0,usb_center)
usb_slot=c.Workplane('YZ',origin=(22,0,usb_center)).slot2D(10.30,3.90).extrude(11)
a=a.cut(usb_mouth.union(usb_slot))
# The circular shoulder in the shell controls outward travel regardless of key rotation.
for angle in angles:
 a=a.cut(axial(turn([(0,21.6),(3.12,21.6),(3.12,25.92),(bore,25.92),
                     (bore,29.70),(2.77,30.10),(2.77,32),(0,32)]),angle))
for angle in range(105,130,6):
 a=a.cut(side(22,1.85,4.1,.92,17.65,angle))
for x,y in case:a=a.cut(disc(.875,16.15,6,x,y))
# A single plane across the three original threaded inserts clears both JST plugs and the header.
b=disc(24.10,post_z,1.6).intersect(rect(54,43,12,3,0,3.65))
b=b.cut(rect(18,14,12,3,-11.28,22.15,.95)).cut(rect(18,14,12,3,11.28,22.15,.95))
b=b.cut(rect(22.2,12,12,3,0,-22.45,.9)).cut(rect(15.35,6.55,12,3,19.4,-8.28,1.15))
b=b.cut(rect(12,11.1,12,3,22,0,.85))
# The recessed edge of the tray stops the button before it can bottom out against the switch.
for angle in angles:
 b=b.cut(rotate(rect(6.5,9.6,12,3,25.89,0,.80),angle))
b=b.edges('|Z').fillet(.48)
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
# The long stem clears the tray; the wider cap stays near the outer guide.
key=turn([(0,face),(2.36,face),(head_radius,face+.09),(head_radius,24.55),
          (retaining_radius,24.92),(retaining_radius,25.51),(cap_radius,25.51),
          (cap_radius,cap-.08),(cap_radius-.08,cap),(0,cap)])
# The 402535 battery and the two existing M2 positions determine the rear cavity.
back_top=36.0
d=(c.Workplane('XZ').moveTo(0,33.4).lineTo(26.15,33.4).lineTo(26.15,27.6)
 .lineTo(29.6,27.6).threePointArc((29.88284,27.71716),(30,28)).lineTo(30,34.57)
 .threePointArc((29.847759,35.335367),(29.414214,35.984214))
 .lineTo(29.398428,back_top).lineTo(0,back_top).close().revolve(360,(0,0),(0,1)))
for x in (-19.6,19.6):
 d=d.union(disc(3.34,27.6,6.05,x,0)).cut(sink(x,0,30.65,27))
# Four short witness marks locate the ring while leaving its adhesive surface flat.
magnet_outer_radius=27.0
for center in (0,90,180,270):
 mark=arc_segment(magnet_outer_radius+.10,magnet_outer_radius+.65,center-4,center+4,35.64,.55,.12)
 d=d.cut(mark)
for name,part in [('01_Front',a),('04_Back_MagSafe',d),('05_PWR',key),('06_BOOT',key)]:
 part=part.clean()
 assert part.val().isValid() and len(part.solids().vals())==1
 if name.startswith('04'):
  part=part.rotate((0,0,0),(0,1,0),180)
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 assert abs(step.val().Volume(1e-8)-part.val().Volume(1e-8)) < .001
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
