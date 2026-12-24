"""PS Vita GXT textures (DXT5, swizzled) inside the Vita's FTEX packs: decode only."""
import struct, numpy as np
def morton(x,y):
    r=0
    for i in range(16):
        r|=((x>>i)&1)<<(2*i)|((y>>i)&1)<<(2*i+1)
    return r
def dxt5_block(b):
    a0,a1=b[0],b[1]; bits=int.from_bytes(b[2:8],'little')
    al=[a0,a1]+([(a0*(7-i)+a1*i)//7 for i in range(1,7)] if a0>a1 else [(a0*(5-i)+a1*i)//5 for i in range(1,5)]+[0,255])
    c0,c1=struct.unpack_from('<HH',b,8); idx=struct.unpack_from('<I',b,12)[0]
    def rgb(c): return [((c>>11)&31)*255//31,((c>>5)&63)*255//63,(c&31)*255//31]
    p0,p1=rgb(c0),rgb(c1)
    cols=[p0,p1,[(2*a+b)//3 for a,b in zip(p0,p1)],[(a+2*b)//3 for a,b in zip(p0,p1)]]
    out=np.zeros((4,4,4),np.uint8)
    for i in range(16):
        out[i//4,i%4,:3]=cols[(idx>>(2*i))&3]; out[i//4,i%4,3]=al[(bits>>(3*i))&7]
    return out
def decode(path, index=0):
    b=open(path,'rb').read(); g=-1
    for _ in range(index+1): g=b.find(b'GXT\0', g+1)
    off,size=struct.unpack_from('<II',b,g+0x20); w,h=struct.unpack_from('<HH',b,g+0x38)
    data=b[g+off:g+off+size]; bw,bh=w//4,h//4
    img=np.zeros((h,w,4),np.uint8)
    m=min(bw,bh)
    for i in range(bw*bh):
        # Vita: morton within square tiles of min(bw,bh)
        tile=i//(m*m); j=i%(m*m)
        x=y=0
        for k in range(16):
            y|=((j>>(2*k))&1)<<k; x|=((j>>(2*k+1))&1)<<k
        if bw>bh: x+=tile*m
        else: y+=tile*m
        img[y*4:y*4+4,x*4:x*4+4]=dxt5_block(data[i*16:i*16+16])
    return img
