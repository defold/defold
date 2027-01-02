
uniform sampler2D tex0;
uniform sampler2D tex1;

varying vec2 var_uv;

void main()
{
    vec4 tex0_color = texture2D(tex0, var_uv);
    vec4 tex1_color = texture2D(tex1, var_uv);
    gl_FragColor = tex0_color * tex1_color;
}
