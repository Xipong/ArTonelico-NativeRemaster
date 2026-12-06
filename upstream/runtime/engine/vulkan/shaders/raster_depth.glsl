// The authored D32 view of integer depth retains its 24-bit contract.
float sample_depth(uint z) { return float(min(z,0xffffffu))/16777216.0; }
