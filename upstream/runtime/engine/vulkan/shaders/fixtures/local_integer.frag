#version 450
layout(input_attachment_index=0,set=0,binding=0) uniform usubpassInput attachment;
layout(location=0) out uint word;
void main(){word=subpassLoad(attachment).x+0x23000107u;}
