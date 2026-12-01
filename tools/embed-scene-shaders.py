import pathlib,struct,subprocess,sys
compiler,source,output=sys.argv[1:]
source=pathlib.Path(source);output=pathlib.Path(output);output.parent.mkdir(parents=True,exist_ok=True)
text='#include <stdint.h>\n'
for name in ['scene.vert','scene.frag','background.frag']:
    spv=output.parent/(name+'.spv')
    subprocess.run([compiler,'-V','--target-env','vulkan1.0',str(source/name),'-o',str(spv)],check=True)
    raw=spv.read_bytes();words=struct.unpack('<%dI'%(len(raw)//4),raw)
    text+='static const uint32_t '+name.replace('.','_')+'[]={'+','.join(hex(x) for x in words)+'};\n'
output.write_text(text)
