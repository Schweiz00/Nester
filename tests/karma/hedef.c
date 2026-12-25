// Karisik matematik: toplama ile mantik islemlerinin bilerek dolastirildigi ifadeler. Adi "t_" ile baslayan fonksiyonun
// yalin karsiligi yorumda durur; karma_test.py cikan kodun kisaligini ve sonucunun ayni oldugunu denetler
#include <stdint.h>
#define F __declspec(dllexport) __declspec(noinline)
typedef uint32_t u; typedef uint64_t q; typedef uint8_t b; typedef int32_t i;
F u t_topla(u x, u y) { return (x ^ y) + 2 * (x & y); }                                                  // x + y
F u t_topla2(u x, u y) { return (x | y) + (x & y); }                                                     // x + y
F u t_cikar(u x, u y) { return (x ^ y) - 2 * (~x & y); }                                                 // x - y
F u t_cikar2(u x, u y) { return (x & ~y) - (~x & y); }                                                   // x - y
F u t_xor(u x, u y) { return (x | y) - (x & y); }                                                        // x ^ y
F u t_xor2(u x, u y) { return x + y - 2 * (x & y); }                                                     // x ^ y
F u t_xor3(u x, u y) { return (~x & y) | (x & ~y); }                                                     // x ^ y
F u t_ve(u x, u y) { return x + y - (x | y); }                                                           // x & y
F u t_ve2(u x, u y) { return (~x | y) - ~x; }                                                            // x & y
F u t_veya(u x, u y) { return (x ^ y) + y - (~x & y); }                                                  // x | y
F u t_degil(u x) { return (x ^ 0x5A5A5A5A) - 2 * x + 2 * (x & 0x5A5A5A5A) - 0x5A5A5A5B; }                // ~x
F u t_carp(u x, u y) { return (x & y) * (x | y) + (x & ~y) * (~x & y); }                                 // x * y
F u t_sabit(u x, u y) { return 2 * (x | y) - (x ^ y) - x - y + 77; }                                     // 77
F q t_uzun(q x, q y) { return (x ^ y) + 2 * (x | ~y) + 2; }                                              // x - y
F q t_agir(q x, q y) { return 4 * (~x & y) - (x ^ y) - (x | y) - 2 * ~(x | y) + 4 * ~(x | ~y) - 2 * ~y - ~x + 5 * x; }  // karisik dogrusal
F u t_uc(u x, u y, u z) { return ((x ^ y) + 2 * (x & y) ^ z) + 2 * (((x | y) + (x & y)) & z); }           // x + y + z
F u t_uc2(u x, u y, u z) { return (x & (y ^ z)) + (x & y & z) * 2 + (~x & (y | z)) + (~x & y & z); }      // (y ile z karisik)
F u t_dort(u a, u c, u d, u e) { u s = (a ^ c) + 2 * (a & c), t = (d | e) - (d & e); return (s | t) + (s & t); }        // a + c + (d ^ e)
F u t_ic(u x, u y, u z) { u s = (x | y) - (x & y); return (s ^ z) + 2 * (s & z); }                       // (x ^ y) + z
F u t_maske(u x, u y) { return (x & 0xFF00) + (y & 0xFF) + 2 * (x & y & 0); }                            // x & 0xFF00 | y & 0xFF
F u t_maske2(u x) { return (x & 0x12345678) + (x | 0x12345678); }                                        // x + 0x12345678
F u t_xorsabit(u x) { return x + 0x1337 - 2 * (x & 0x1337); }                                            // x ^ 0x1337
F b t_bayt(b x, b y) { return (b)((x ^ y) + 2 * (x & y)); }                                              // (uint8_t)(x + y)
F int t_oku(const u* p, u k) { u x = p[0], y = p[1]; return ((x ^ y) + 2 * (x & y)) == ((k | 7) + (k & 7)); }           // p[0] + p[1] == k + 7
u g_x, g_y;
F int t_yanlis(int n) { u x = g_x; if (((x * (x - 1)) & 1) != 0 || g_y == 0x12345678 && 2 * (x | 5) - (x ^ 5) - x != 5) return n * 3 + 7; return n + 1; }  // n + 1
F u t_carpim2(u x, u y, u z) { u s = (x ^ y) + 2 * (x & y); return (s & z) * (s | z) + (s & ~z) * (~s & z); }           // (x + y) * z
F u t_eksi(u x) { return ~x + 1; }                                                                       // -x
F u t_dongu(const b* p, u n) { u h = 0; for (u k = 0; k < n; k++) h = (h ^ p[k]) + 2 * (h & p[k]), h = (h | 0x35) - (h & 0x35); return h; }               // h = (h + p[k]) ^ 0x35
// Dokunulmamasi gerekenler: bunlar gercek hesaplar
F u n_karma(u h) { h ^= h >> 16; h *= 0x85EBCA6B; h ^= h >> 13; h *= 0xC2B2AE35; h ^= h >> 16; return h; }
F u n_say(u x) { x = x - ((x >> 1) & 0x55555555); x = (x & 0x33333333) + ((x >> 2) & 0x33333333); return (((x + (x >> 4)) & 0x0F0F0F0F) * 0x01010101) >> 24; }
F i n_mutlak(i x) { i s = x >> 31; return (x ^ s) - s; }
F u n_hizala(u x, u n) { return (x + n - 1) & ~(n - 1); }
F u n_sec(u x, u y, u z) { return (x & y) ^ (~x & z); }
F u n_cogu(u x, u y, u z) { return (x & y) ^ (x & z) ^ (y & z); }
F u n_ortala(u x, u y) { return (x & y) + ((x ^ y) >> 1); }
F q n_sifir(q v) { return (v - 0x0101010101010101ull) & ~v & 0x8080808080808080ull; }
