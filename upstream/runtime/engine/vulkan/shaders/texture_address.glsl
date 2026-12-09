int wrap_coord(int v,int size,uint m,uint mn,uint mx) {
    switch (m) {
    case 0u: return v & (size-1);
    case 1u: return clamp(v,0,size-1);
    case 2u: return clamp(v,int(mn),int(mx));
    default: return int((uint(v)&mn)|mx);
    }
}
