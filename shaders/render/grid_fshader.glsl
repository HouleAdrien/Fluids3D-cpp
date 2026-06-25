#version 150

// Include the following line to declare the texture function
#extension GL_ARB_texture_query_lod : enable

// Inputs from the vertex shader
in vec3 v_position;
in vec3 v_normal;
in vec2 Tex;

out vec4 fragColor;

// Uniforms
uniform vec3 light_position;
uniform float maxHeight;
uniform float waterBase;   // R4: still-water level -> wet-sand band just above the waterline

uniform sampler2D gTextureHeight0;
uniform sampler2D gTextureHeight1;
uniform sampler2D gTextureHeight2;
uniform sampler2D gTextureHeight3;

vec4 CalcTexColor() {
    vec4 TexColor;
    float Height = v_position.y;

    // Define thresholds as percentages of maxHeight
    float heightThreshold1 = maxHeight * 0.05;
    float heightThreshold2 = maxHeight * 0.40;
    float heightThreshold3 = maxHeight * 0.55;

    if (Height < heightThreshold1) {
        TexColor = texture(gTextureHeight0, Tex);
    } else if (Height < heightThreshold2) {
        TexColor = mix(texture(gTextureHeight0, Tex), texture(gTextureHeight1, Tex), (Height - heightThreshold1) / (heightThreshold2 - heightThreshold1));
    } else if (Height < heightThreshold3) {
        TexColor = mix(texture(gTextureHeight1, Tex), texture(gTextureHeight2, Tex), (Height - heightThreshold2) / (heightThreshold3 - heightThreshold2));
    } else {
        TexColor = texture(gTextureHeight3, Tex);
    }

    return TexColor;
}


void main() {
    vec4 TexColor = CalcTexColor();

    vec3 L = normalize(light_position - v_position); // Direction to the light
    float NL = max(dot(normalize(v_normal), L), 0.0); // Diffuse lighting factor
    vec3 litColor = TexColor.rgb * (0.28 + 0.72 * NL); // R4/R6: ambient floor -> beach never pure black

    // R4: wet-sand band. Sand within ~2.5 m ABOVE the still-water line is "recently washed" -> darker
    // and a touch glossier, so the beach doesn't read as a hard dry edge against the surf. Below the
    // waterline is underwater (the water shader fades over it); we only tint the dry side.
    float aboveWater = v_position.y - waterBase;
    float wet = (1.0 - smoothstep(0.0, 2.5, aboveWater)) * step(0.0, aboveWater);
    litColor *= mix(1.0, 0.72, wet);                          // darken when wet (gentle -> not near-black)
    litColor += vec3(0.05) * wet * pow(NL, 8.0);             // faint wet sheen

    fragColor = vec4(litColor, 1);
}
