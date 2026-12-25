// Model matrix of one instance, as the three rows that are not constant.
layout(location = 7) in vec4 instanceRow0;
layout(location = 8) in vec4 instanceRow1;
layout(location = 9) in vec4 instanceRow2;

vec3 instancePoint(vec3 p) {
    vec4 point = vec4(p, 1.0);
    return vec3(dot(instanceRow0, point), dot(instanceRow1, point),
                dot(instanceRow2, point));
}

vec3 instanceDirection(vec3 d) {
    return vec3(dot(instanceRow0.xyz, d), dot(instanceRow1.xyz, d),
                dot(instanceRow2.xyz, d));
}

// Direction perpendicular to a transformed surface; not of unit length. The
// cofactors are the inverse transpose without the division by the determinant.
vec3 instanceNormal(vec3 n) {
    vec3 c0 = cross(instanceRow1.xyz, instanceRow2.xyz);
    vec3 c1 = cross(instanceRow2.xyz, instanceRow0.xyz);
    vec3 c2 = cross(instanceRow0.xyz, instanceRow1.xyz);
    vec3 normal = vec3(dot(c0, n), dot(c1, n), dot(c2, n));
    return dot(instanceRow0.xyz, c0) < 0.0 ? -normal : normal;
}
