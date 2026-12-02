// The console container build of the same shader, compiled with the Xbox GDK's
// xdxc for cs_6_6. It uses only SV_DispatchThreadID, so it carries no xbox.*
// memory intrinsic and retargeting it produces a module the PC validator signs;
// it is the fixture for the "retargeted container creates on D3D12" test.
#define RS "RootFlags(0)"

[RootSignature(RS)]
[numthreads(32,1,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x == 0xdeadbeefu && id.y == 7u)
    {
        uint unused = id.z;
        (void)unused;
    }
}
