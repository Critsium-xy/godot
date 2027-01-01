"""Build the native Pair shader set from SDK SPIR-V. Requires DXC 6.0 and translate.exe on PATH."""
import sys,os,subprocess,shutil
from pathlib import Path
out=Path(__file__).resolve().parent
tmp=Path(sys.argv[1]).resolve()
dxc=shutil.which('dxc.exe') or str(sorted(Path('C:/Program Files (x86)/Windows Kits/10/bin').glob('*/x64/dxc.exe'))[-1])
env=dict(os.environ,PL_SPV=str(tmp))
subprocess.run(['node',str(out.parent/'compile.cjs')],env=env,check=True)
with (out/'dxil.inl').open('w', newline='\n') as f:
 for e in [0,2]:
  for stage in ['input','light','resolve','sharpen','meter','lightFixed','resolveFixed','fastFullFixed','guard','guardFixed','plainFixed','fastFixed','pairMaskFixed','fastMaskFixed','echoFixed','echo','pulseFixed','pulse','qualityFixed','quality']:
   if e==0 and stage.startswith(('echo','pulse','quality')):continue
   if stage=='plainFixed':f.write('#ifdef PL_DX12_AUDIT\n')
   if e==0 and stage=='pairMaskFixed':f.write('#endif\n')
   n=stage+str(e)
   h=tmp/(n+'.hlsl');obj=tmp/(n+'.dxil')
   source=n.replace('Fixed','Stable') if stage in ('echoFixed','pulseFixed','qualityFixed') else n.replace('Fixed','')
   subprocess.run([str(tmp/'translate.exe'),str(tmp/(source+'.spv')),str(h)],check=True)
   text=h.read_text().replace('cbuffer Config\n','cbuffer Config : register(b0)\n')
   h.write_text(text)
   subprocess.run([dxc,'-T','cs_6_0','-E','main','-HV','2018','-O3','-Qstrip_debug','-Qstrip_reflect','-D','SPIRV_CROSS_CONSTANT_ID_0='+('false' if 'Fixed' in n else 'true'),'-D','SPIRV_CROSS_CONSTANT_ID_1=4','-Fo',str(obj),str(h)],check=True)
   data=obj.read_bytes()
   f.write('static const unsigned char '+n+'[]={\n')
   for j in range(0,len(data),32):f.write(','.join(map(str,data[j:j+32]))+',\n')
   f.write('};\n')
   print(n,len(data))
   if e==2 and stage=='fastMaskFixed':f.write('#endif\n')
