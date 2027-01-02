
uniform vec4 user_var1; // to test render constants
uniform vec4 user_var2; // to test render constants

void main()
{
    gl_FragColor = user_var1 + user_var2;
}
