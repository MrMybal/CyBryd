void write(Body@ b) {
    b.position = Vec3(1, 2, 3);
    b.size = Vec2(5, 6);
    b.color = Vec4(0.25f, 0.5f, 0.75f, 1);
    b.rotation = Quat(0, 0, 0.6f, 0.8f);
    b.world = DVec3(4e12 + 0.5, -2, 3);
    b.mode = Mode::Run;
    b.tag = "hero";
}

double world(Body@ b) {
    return b.world.x;
}

float size(Body@ b) {
    return b.size.x + b.size.y;
}

float rotation(Body@ b) {
    return b.rotation.w;
}

Mode mode(Body@ b) {
    return b.mode;
}

Mode cycle(Body@ b) {
    return b.cycle();
}

Vec3 offset(Body@ b) {
    return b.offset(Vec3(1, 1, 1));
}

string tag(Body@ b) {
    return b.tag;
}
