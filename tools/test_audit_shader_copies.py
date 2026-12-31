#!/usr/bin/env python3
"""What audit_shader_copies.py has to find, and what it has to leave alone. The shaders here are made up."""
import sys

from audit_shader_copies import copies

THEIRS = [("made-up.fx", """
float4 LampPS( VS_OUTPUT v, uniform bool warm ) : COLOR0
{
    float3 wood = tex2D( grainSampler, v.uv.xy * 3.5 ).rgb;    // the table
    float gleam = pow( saturate( dot( reflect( -lampDir, v.normal ), v.view )), 17 );
    float3 colour = lerp( wood, lampColour.rgb, 0.35 ) + gleam * glossColour * wood.g;
    if ( warm ) colour *= float3( 1.1, 0.95, 0.7 );
    return float4( colour, 0.25f );
}""")]
TRANSLATED = """
    vec3 wood = texture(grainSampler, v.uv.xy * 3.5).rgb;
    float gleam = pow(saturate(dot(reflect(-lampDir, v.normal), v.view)), 17.0);
    vec3 colour = mix(wood, lampColour.rgb, 0.35) + gleam * glossColour * wood.g;"""
RENAMED = TRANSLATED.replace("wood", "base").replace("gleam", "shine").replace("colour", "result").replace("lamp", "sun")
ANEW = """
// lerp( wood, lampColour.rgb, 0.35 ) + gleam * glossColour * wood.g; if ( warm ) colour *= float3( 1.1, 0.95, 0.7 );
vec3 lit(vec3 table) {
    vec3 mirrored = reflect(-lamp.direction, normal);
    float shine = pow(max(dot(mirrored, toEye), 0.0), 17.0);
    return mix(table, lamp.colour, 0.35) + table.g * shine * gloss;
}"""

wrong = []
for name, text, found in (("translated word by word", TRANSLATED, True), ("and with other names", RENAMED, True),
                          ("the same sum, written anew", ANEW, False), ("nothing", "", False)):
    if bool(list(copies([(name, text)], THEIRS))) != found:
        wrong.append(f"{name}: {'not found' if found else 'found'}")
print("\n".join(wrong) or "PASS: two copies found, two texts left alone")
sys.exit(1 if wrong else 0)
