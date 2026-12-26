// Colours for an HDR10 display, for the shaders of runtime/vk_hdr_pass.c. Ours are linear with the primaries of Rec. 709, the
// display's are PQ codes (SMPTE ST 2084, 1.0 for 10000 nits) with those of Rec. 2020 (the matrix: ITU-R BT.2087).

vec3 light_of_srgb(vec3 code) {
    vec3 dark = code / 12.92, rest = pow((code + 0.055) / 1.055, vec3(2.4));
    return mix(dark, rest, greaterThan(code, vec3(0.04045)));
}

// white: the nits of 1.0; most: the nits no channel goes past
vec3 pq_of_light(vec3 light, float white, float most) {
    vec3 wide = vec3(dot(light, vec3(0.6274, 0.3293, 0.0433)), dot(light, vec3(0.0691, 0.9195, 0.0114)), dot(light, vec3(0.0164, 0.0880, 0.8956)));
    vec3 part = clamp(min(wide * white, vec3(most)) / 10000.0, 0.0, 1.0);
    vec3 bent = pow(part, vec3(2610.0 / 16384.0));
    return pow((3424.0 / 4096.0 + 2413.0 / 128.0 * bent) / (1.0 + 2392.0 / 128.0 * bent), vec3(2523.0 / 32.0));
}
