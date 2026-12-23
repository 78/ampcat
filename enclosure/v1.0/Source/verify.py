from OCC.Core.STEPControl import STEPControl_Reader
from OCC.Core.BRepCheck import BRepCheck_Analyzer
from OCC.Extend.TopologyUtils import TopologyExplorer
from OCC.Core.Bnd import Bnd_Box
from OCC.Core.BRepBndLib import brepbndlib
import glob
for n in glob.glob('*.step'):
 a=STEPControl_Reader();assert a.ReadFile(n)==1
 a.TransferRoots();s=a.OneShape();b=Bnd_Box();brepbndlib.Add(s,b);print(n,len(list(TopologyExplorer(s).solids())),BRepCheck_Analyzer(s).IsValid(),[round(x,4)for x in b.Get()],flush=True)
