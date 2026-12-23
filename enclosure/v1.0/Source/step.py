from OCC.Core.STEPControl import STEPControl_Writer,STEPControl_AsIs
from OCC.Core.BRepTools import breptools
from OCC.Core.TopoDS import TopoDS_Shape
from OCC.Core.BRep import BRep_Builder
from OCC.Core.Interface import Interface_Static
import sys
for name in sys.argv[1:]:
 s=TopoDS_Shape()
 breptools.Read(s,name,BRep_Builder())
 w=STEPControl_Writer()
 Interface_Static.SetIVal('write.step.assembly',0)
 print(w.Transfer(s,STEPControl_AsIs))
 w.Write(name[:-5]+'.step')
