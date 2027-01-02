/* SPDX-License-Identifier: Apache-2.0 */
/* The component builder closes component imports to the host ABI plus the
 * mem/str primitives. The worker's control-file parser needs strchr and its
 * interval math needs 64-bit division: provide both locally so the ELF
 * carries no unresolved imports. */
#include <stddef.h>
#include <stdint.h>

char *
strchr(const char *string, int character)
{
	const unsigned char needle = (unsigned char)character;
	while(*string != '\0') {
		if((unsigned char)*string == needle) return (char *)string;
		++string;
	}
	return needle == 0U ? (char *)string : NULL;
}

unsigned long long
__udivdi3(unsigned long long dividend, unsigned long long divisor)
{
	if(divisor == 0ULL) return 0ULL;
	unsigned long long quotient = 0ULL;
	unsigned long long remainder = 0ULL;
	for(unsigned bit = 0; bit < 64U; ++bit) {
		remainder = (remainder << 1U) | (dividend >> 63U);
		dividend <<= 1U;
		quotient <<= 1U;
		if(remainder >= divisor) {
			remainder -= divisor;
			quotient |= 1ULL;
		}
	}
	return quotient;
}
