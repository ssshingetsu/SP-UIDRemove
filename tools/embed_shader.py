"""Turn a compiled shader (.cso) into a C header: python embed_shader.py in.cso out.h"""
import sys
data = open(sys.argv[1], "rb").read()
rows = ",\n".join(", ".join(f"0x{b:02x}" for b in data[i:i + 16]) for i in range(0, len(data), 16))
open(sys.argv[2], "w").write(f"// Generated from {sys.argv[1]} - do not edit\nstatic const unsigned char kPatchedShader[] = {{\n{rows}\n}};\n")
print(f"{sys.argv[2]}: {len(data)} bytes")
