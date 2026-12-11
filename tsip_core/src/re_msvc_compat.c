#ifdef _WIN32

#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
#include <string.h>
#include <re_types.h>
#include <re_sa.h>

int net_inet_pton(const char *addr, struct sa *sa)
{
	if (!addr || !sa)
		return EINVAL;

	if (inet_pton(AF_INET, addr, &sa->u.in.sin_addr) == 1) {
		sa->u.in.sin_family = AF_INET;
		return 0;
	}
#ifdef HAVE_INET6
	if (inet_pton(AF_INET6, addr, &sa->u.in6.sin6_addr) == 1) {
		sa->u.in6.sin6_family = AF_INET6;
		return 0;
	}
#endif
	return EINVAL;
}

#endif /* _WIN32 */
