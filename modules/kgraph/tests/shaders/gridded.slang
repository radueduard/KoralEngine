// A mesh, as many times as a buffer has matrices, each where its own puts it: a Draw's instances, of a BufferBuilder.

StructuredBuffer<float4x4> matrices;

struct VertexOut {
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOut vertexMain(float3 position : POSITION, uint index : SV_InstanceID)
{
    VertexOut output;
    const float4 placed = mul(float4(position, 1.0), matrices[index]);
    output.position = float4(placed.x, placed.z, 0.5, 1.0);     // seen from above: the grid's x and z across the picture
    return output;
}

[shader("fragment")]
float4 fragmentMain() : SV_Target
{
    return float4(0.0, 1.0, 0.0, 1.0);
}
