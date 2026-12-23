/* The boot worker prepares both expansion stages before play. */
#include <math.h>
static ID3D11GeometryShader *s_expand[2];

static ID3D11GeometryShader *expand_shader(int topo)
{
    return s_expand[topo];
}
