// What the lights' cubes hold: one light's, by a view of its own, and every one's, by one view of them all.

RWStructuredBuffer<float> results;
SamplerState sampler;

TextureCube<float> cube;

// The depth a light's own cube has towards `towards`, and the other way.
[shader("compute")]
[numthreads(1, 1, 1)]
void one(uniform float3 towards, uniform uint at)
{
    results[at * 2] = cube.SampleLevel(sampler, towards, 0);
    results[at * 2 + 1] = cube.SampleLevel(sampler, -towards, 0);
}

TextureCubeArray<float> cubes;

// The same of two lights, each by its number.
[shader("compute")]
[numthreads(1, 1, 1)]
void all()
{
    results[0] = cubes.SampleLevel(sampler, float4(0, -1, 0, 0), 0);
    results[1] = cubes.SampleLevel(sampler, float4(0, 1, 0, 0), 0);
    results[2] = cubes.SampleLevel(sampler, float4(-1, 0, 0, 1), 0);
    results[3] = cubes.SampleLevel(sampler, float4(1, 0, 0, 1), 0);
}
