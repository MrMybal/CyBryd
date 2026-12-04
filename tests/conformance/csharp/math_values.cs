// Conformance: math_values. Math values, enums and strings both ways.
using CyBryd;

public static class Script
{
    private static CyRef Body => Cy.Type("Body");
    private static Value Read(CyObject b, string field) => Cy.Get(Cy.Field(Body, field), b);
    private static void Write(CyObject b, string field, Value v) => Cy.Set(Cy.Field(Body, field), b, v);

    public static void write(CyObject b)
    {
        Write(b, "position", new Vec3(1, 2, 3));
        Write(b, "size", new Vec2(5, 6));
        Write(b, "color", new Vec4(0.25f, 0.5f, 0.75f, 1));
        Write(b, "rotation", new Quat(0, 0, 0.6f, 0.8f));
        Write(b, "world", new DVec3(4e12 + 0.5, -2, 3));
        Write(b, "mode", Cy.EnumValue("Mode", "Run"));
        Write(b, "tag", "hero");
    }

    public static double world(CyObject b) => Read(b, "world").AsDVec3().X;

    public static float size(CyObject b)
    {
        Vec2 s = Read(b, "size").AsVec2();
        return s.X + s.Y;
    }

    public static float rotation(CyObject b) => Read(b, "rotation").AsQuat().W;

    public static long mode(CyObject b) => Read(b, "mode").AsLong();

    public static long cycle(CyObject b) => Cy.Call(Cy.Method(Body, "cycle"), b).AsLong();

    public static Vec3 offset(CyObject b) => Cy.Call(Cy.Method(Body, "offset"), b, new Vec3(1, 1, 1)).AsVec3();

    public static string tag(CyObject b) => Read(b, "tag").AsString() ?? "";
}
