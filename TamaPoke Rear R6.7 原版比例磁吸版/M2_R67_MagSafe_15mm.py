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
case=[(25.78*cos(radians(a)),25.78*sin(radians(a))) for a in (54,196,294)]
# Z increases from the display towards the rear cover. The keyed stack bypasses the glass.
post_z = 12.49
seat_top = post_z + 4.0
# The ends of the three arcs locate the tray in rotation. The shelf is outside the glass bore.
arcs = [(21,46,21.4),(160,188,19.9),(-56,-27,21.65)]
end_clearance_deg = .32
rim_radius = 27.00
rim_thickness = 2.31
rim_screw_seat = 14.42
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
front_height=15.0
band_end=19.50
carrier_end=27.10
a=(c.Workplane('XZ').moveTo(23.80,0).lineTo(28.8,0).lineTo(29.414214,.614214)
 .threePointArc((29.847759,1.263060),(30,2.028428)).lineTo(30,front_height-.40)
 .threePointArc((29.88284,front_height-.11716),(29.6,front_height)).lineTo(25.06,front_height)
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
for x,y in case:a=a.cut(disc(.875,11.40,5,x,y))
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
 # The 90-degree seat keeps the entire screw head below the 15 mm shell seam.
 b=b.union(rim.cut(sink(x,y,rim_screw_seat,11,1.23)))
for x,y in lcd:
 # Leave a full perimeter around the seat while clearing the BOOT flange.
 b=b.union(disc(2.80,post_z,seat_top-post_z,x,y)).cut(sink(x,y,seat_top,11,1.15))
# The long stem clears the tray; the wider cap stays near the outer guide.
key=turn([(0,face),(2.36,face),(head_radius,face+.09),(head_radius,24.55),
          (retaining_radius,24.92),(retaining_radius,25.51),(cap_radius,25.51),
          (cap_radius,cap-.08),(cap_radius-.08,cap),(0,cap)])
# A stepped shoulder carries the three front screws into the continuous inner ring.
# The inward slope clears the GNSS tray and thickens the wall beside the driver wells.
carrier_inner_radius=22.0
k=turn([(0,carrier_end),(25.80,carrier_end),(25.80,22.00),(28.30,19.50),
        (28.50,19.50),(28.50,front_height),(23.60,front_height),
        (23.60,16.60),(carrier_inner_radius,18.20),(carrier_inner_radius,25.38),
        (21.38,26.00),(0,26.00)])
# The coax reaches the tray outside the inner ring only on this small arc.
coax_relief=(c.Workplane('XZ').polyline([(21.84,16.90),(22.00,16.90),(23.05,17.95),
 (23.05,19.55),(22.00,20.60),(21.84,20.60)]).close().revolve(20,(0,0),(0,1)))
k=k.cut(rotate(coax_relief,-56))
for x,y in case:
 k=k.cut(sink(x,y,18.05,14.75,1.26))
for angle in range(105,130,6):
 k=k.cut(side(20.60,1.85,3.10,.90,17.52,angle))
rear_screws=(-19.60,19.60)
for x in rear_screws:
 k=k.union(disc(2.92,20.60,carrier_end-20.60,x,0)).cut(disc(.875,22.80,5,x,0))
locator=rect(35.4,25.4,23.8,2.4,0,0,4.7).cut(rect(32.5,22.5,23,5,0,0,3.25))
locator=locator.cut(rect(28,35,23,6,0,0,1)).cut(rect(42,11,23,6,0,0,1))
locator=locator.cut(rect(9,12,23,6,-16,11,1))
k=k.union(locator)
# Only the battery harness crosses this floor. The hole stays separate from the screw wells.
battery_passage=(7.60,4.90)
battery_passage_center=(1.60,19.15)
k=k.cut(rect(*battery_passage,24.7,3.0,*battery_passage_center,1.25))
# An adhesive pad holds the cell against the lid; low stops only locate its edges.
rear_height=15.0
back_top=band_end+rear_height
rear_floor=32.15
d=(c.Workplane('XZ').moveTo(0,rear_floor).lineTo(26.15,rear_floor).lineTo(26.15,21.95)
 .lineTo(28.60,band_end).lineTo(29.6,band_end)
 .threePointArc((29.88284,band_end+.11716),(30,band_end+.40))
 .lineTo(30,back_top-2.028428)
 .threePointArc((29.847759,back_top-1.263060),(29.414214,back_top-.614214))
 .lineTo(28.8,back_top).lineTo(0,back_top).close().revolve(360,(0,0),(0,1)))
for x in rear_screws:
 d=d.union(disc(3.34,carrier_end,rear_floor-carrier_end+.25,x,0))
 d=d.cut(sink(x,0,carrier_end+3.05,carrier_end-.35))
for side_sign in (-1,1):
 for y in (-12,10):
  d=d.union(rect(1.30,6.50,rear_floor-.95,1.17,side_sign*13.55,y,.35))
 for y in (-19.0,19.0):
  d=d.union(rect(5.50,1.20,rear_floor-.95,1.17,side_sign*8.9,y,.35))
# The witness marks leave an unbroken flat adhesive face for the external magnet.
magnet_outer_radius=27.0
for center in (0,90,180,270):
 mark=arc_segment(magnet_outer_radius+.10,magnet_outer_radius+.65,center-4,center+4,back_top-.36,.55,.12)
 d=d.cut(mark)
for name,part in [('01_Front',a),('02_GNSS',b),('03_Carrier',k),('04_Back_MagSafe',d),('05_PWR',key),('06_BOOT',key)]:
 part=part.clean()
 assert part.val().isValid() and len(part.solids().vals())==1
 if name.startswith(('03','04')):
  part=part.rotate((0,0,0),(0,1,0),180)
 part=part.translate((0,0,-part.val().BoundingBox().zmin))
 c.exporters.export(part,str(out/'STEP'/(name+'.step')))
 step=c.importers.importStep(str(out/'STEP'/(name+'.step')))
 assert step.val().isValid() and len(step.solids().vals())==1
 assert abs(step.val().Volume(1e-8)-part.val().Volume(1e-8)) < .001
 c.exporters.export(step,str(out/'STL'/(name+'.stl')),tolerance=.008,angularTolerance=.07,opt={'relative':False})
