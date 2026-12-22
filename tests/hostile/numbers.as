// tests/HostileTests.cpp: whole numbers of 64 bits come and go as they are, and none is cut to fit.
int64 echo(int64 x) { return x; }
uint64 fetch() { return Gate::serial(); }
int known(uint64 id) { return id == Gate::serial() && Gate::same(id) ? 1 : 0; }

int tiny(int8 x) { return x; }
int small(uint16 x) { return x; }
int whole(int x) { return x; }
uint64 natural(uint64 x) { return x; }
float real(float x) { return x; }
