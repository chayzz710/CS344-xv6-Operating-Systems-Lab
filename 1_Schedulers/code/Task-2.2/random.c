// Park-Miller pseudo-random number generator
static unsigned int next = 1;
void srand(unsigned int seed) {
next = seed;
}
unsigned int rand(void) {
next = next * 1103515245 + 12345;
return (unsigned int)(next/65536) % 32768;
}