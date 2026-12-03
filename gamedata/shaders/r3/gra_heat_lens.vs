float4x4 m_WVP;

float4 main(float4 position : POSITION) : SV_Position
{
    return mul(m_WVP, position);
}
