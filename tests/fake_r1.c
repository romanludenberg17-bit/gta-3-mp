/* tiny stand-in for libR1.so: caller() calls target() through the PLT */
int target(void) { return 1; }
int caller(void) { return target() * 10; }
