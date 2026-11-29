// The fragment probe: a constant colour, no descriptors at all.
#version 450
layout(location = 0) out vec4 colour;
void main() { colour = vec4(1.0, 0.5, 0.25, 1.0); }
