cmake_minimum_required(VERSION 3.20)
project(tsip_core_modern LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
	add_compile_definitions(
		_CRT_SECURE_NO_WARNINGS
		_WINSOCK_DEPRECATED_NO_WARNINGS
		_USE_MATH_DEFINES
	)
endif()

# ---------------------------------------------------------------------------
# 0. OpenSSL (TLS 1.2+ / SRTP) — never use legacy in-tree OpenSSL 1.1.1d
# ---------------------------------------------------------------------------
if(NOT DEFINED OPENSSL_ROOT_DIR AND EXISTS "C:/Program Files/OpenSSL-Win64")
	set(OPENSSL_ROOT_DIR "C:/Program Files/OpenSSL-Win64")
endif()
find_package(OpenSSL 3.0 QUIET)
set(TSIP_USE_TLS_SRTP OFF)
if(OPENSSL_FOUND AND OPENSSL_VERSION VERSION_GREATER_EQUAL "3.0.0")
	set(TSIP_USE_TLS_SRTP ON)
	message(STATUS "tSIP: OpenSSL ${OPENSSL_VERSION} found — enabling TLS and SDES-SRTP")
else()
	message(STATUS "tSIP: OpenSSL >= 3.0 not found — building without TLS/SRTP")
endif()

# ---------------------------------------------------------------------------
# 1. re (Creytiv SIP/SDP/DNS/Event library)
# ---------------------------------------------------------------------------
set(RE_SOURCES
	re/src/av1/av1_pkt.c
	re/src/av1/depack.c
	re/src/av1/obu.c
	re/src/base64/b64.c
	re/src/conf/conf.c
	re/src/crc32/crc32.c
	re/src/dbg/dbg.c
	re/src/dns/client.c
	re/src/dns/cstr.c
	re/src/dns/dname.c
	re/src/dns/dns_hdr.c
	re/src/dns/ns.c
	re/src/dns/rr.c
	re/src/dns/rrlist.c
	re/src/fmt/ch.c
	re/src/fmt/hexdump.c
	re/src/fmt/pl.c
	re/src/fmt/print.c
	re/src/fmt/prm.c
	re/src/fmt/regex.c
	re/src/fmt/str.c
	re/src/fmt/str_error.c
	re/src/fmt/time.c
	re/src/h264/getbit.c
	re/src/h264/h264_nal.c
	re/src/h264/sps.c
	re/src/hash/func.c
	re/src/hash/hash.c
	re/src/hmac/hmac.c
	re/src/hmac/hmac_sha1.c
	re/src/httpauth/basic.c
	re/src/httpauth/digest.c
	re/src/ice/cand.c
	re/src/ice/candpair.c
	re/src/ice/chklist.c
	re/src/ice/comp.c
	re/src/ice/connchk.c
	re/src/ice/gather.c
	re/src/ice/ice.c
	re/src/ice/icem.c
	re/src/ice/icesdp.c
	re/src/ice/icestr.c
	re/src/ice/stunsrv.c
	re/src/ice/util.c
	re/src/jbuf/jbuf.c
	re/src/list/list.c
	re/src/main/init.c
	re/src/main/main.c
	re/src/main/method.c
	re/src/mbuf/mbuf.c
	re/src/md5/md5.c
	re/src/md5/wrap.c
	re/src/mem/mem.c
	re/src/mod/mod.c
	re/src/mqueue/mqueue.c
	re/src/msg/ctype.c
	re/src/msg/msg_param.c
	re/src/natbd/filtering.c
	re/src/natbd/genalg.c
	re/src/natbd/hairpinning.c
	re/src/natbd/lifetime.c
	re/src/natbd/mapping.c
	re/src/natbd/natstr.c
	re/src/net/if.c
	re/src/net/net.c
	re/src/net/net_sock.c
	re/src/net/netstr.c
	re/src/net/rt.c
	re/src/net/sockopt.c
	re/src/rtp/fb.c
	re/src/rtp/member.c
	re/src/rtp/ntp.c
	re/src/rtp/pkt.c
	re/src/rtp/rtcp.c
	re/src/rtp/rtp.c
	re/src/rtp/rtp_rr.c
	re/src/rtp/sdes.c
	re/src/rtp/sess.c
	re/src/rtp/source.c
	re/src/sa/ntop.c
	re/src/sa/printaddr.c
	re/src/sa/sa.c
	re/src/sdp/format.c
	re/src/sdp/media.c
	re/src/sdp/sdp_attr.c
	re/src/sdp/sdp_msg.c
	re/src/sdp/sdp_str.c
	re/src/sdp/session.c
	re/src/sip/addr.c
	re/src/sip/auth.c
	re/src/sip/cseq.c
	re/src/sip/ctrans.c
	re/src/sip/dialog.c
	re/src/sip/keepalive.c
	re/src/sip/keepalive_udp.c
	re/src/sip/reply.c
	re/src/sip/request.c
	re/src/sip/sip.c
	re/src/sip/sip_access_url.c
	re/src/sip/sip_alert_info.c
	re/src/sip/sip_call_info.c
	re/src/sip/sip_msg.c
	re/src/sip/sip_reason.c
	re/src/sip/sip_transp.c
	re/src/sip/strans.c
	re/src/sip/via.c
	re/src/sipevent/notify.c
	re/src/sipevent/sipevent_listen.c
	re/src/sipevent/sipevent_msg.c
	re/src/sipevent/subscribe.c
	re/src/sipreg/reg.c
	re/src/sipsess/accept.c
	re/src/sipsess/ack.c
	re/src/sipsess/close.c
	re/src/sipsess/connect.c
	re/src/sipsess/info.c
	re/src/sipsess/listen.c
	re/src/sipsess/modify.c
	re/src/sipsess/sip_sess.c
	re/src/sipsess/sipsess_reply.c
	re/src/sipsess/sipsess_request.c
	re/src/stun/dnsdisc.c
	re/src/stun/stun.c
	re/src/stun/stun_addr.c
	re/src/stun/stun_attr.c
	re/src/stun/stun_ctrans.c
	re/src/stun/stun_hdr.c
	re/src/stun/stun_ind.c
	re/src/stun/stun_keepalive.c
	re/src/stun/stun_msg.c
	re/src/stun/stun_rep.c
	re/src/stun/stun_req.c
	re/src/stun/stunstr.c
	re/src/sxmlc/sxmlc.c
	re/src/sxmlc/sxmlsearch.c
	re/src/sys/endian.c
	re/src/sys/fs.c
	re/src/sys/rand.c
	re/src/sys/sleep.c
	re/src/sys/sys.c
	re/src/sys/sys_time.c
	re/src/tcp/tcp.c
	re/src/tcp/tcp_high.c
	re/src/telev/telev.c
	re/src/thread/thread.c
	re/src/tmr/tmr.c
	re/src/udp/udp.c
	re/src/uri/ucmp.c
	re/src/uri/uri.c
	re/src/uri/uric.c
)

if(TSIP_USE_TLS_SRTP)
	list(APPEND RE_SOURCES
		re/src/aes/aes.c
		re/src/srtp/misc.c
		re/src/srtp/replay.c
		re/src/srtp/srtcp.c
		re/src/srtp/srtp.c
		re/src/srtp/stream.c
		re/src/tls/openssl/tls.c
		re/src/tls/openssl/tls_tcp.c
		re/src/tls/openssl/tls_udp.c
	)
endif()

if(WIN32)
	list(APPEND RE_SOURCES
		re/src/dns/win32/srv.c
		re/src/lock/win32/win32_lock.c
		re/src/mod/win32/dll.c
		re/src/mqueue/win32/pipe.c
		re/src/net/win32/wif.c
		re/src/thread/thread_win32.c
	)
else()
	list(APPEND RE_SOURCES
		re/src/sa/pton.c
		re/src/lock/rwlock.c
		re/src/mod/dl.c
		re/src/mqueue/pipe.c
		re/src/net/posix/pif.c
		re/src/thread/posix.c
	)
endif()

add_library(re STATIC ${RE_SOURCES})
target_include_directories(re
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}/re/include
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/dns
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/lock
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/mod
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/mqueue
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/net
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/sxmlc
		${CMAKE_CURRENT_SOURCE_DIR}/re/src/thread
)
if(WIN32)
	target_compile_definitions(re PUBLIC WIN32 HAVE_SELECT HAVE_IO_H)
	target_link_libraries(re PUBLIC ws2_32 iphlpapi winmm)
	if(TSIP_USE_TLS_SRTP)
		target_link_libraries(re PUBLIC crypt32)
	endif()
else()
	target_compile_definitions(re PUBLIC HAVE_SELECT HAVE_PTHREAD HAVE_INET_PTON HAVE_INET_NTOP)
	target_link_libraries(re PUBLIC pthread)
endif()

if(TSIP_USE_TLS_SRTP)
	target_compile_definitions(re PUBLIC USE_OPENSSL USE_TLS TLS_BIO_OPAQUE TSIP_HAS_TLS_SRTP=1)
	target_link_libraries(re PUBLIC OpenSSL::SSL OpenSSL::Crypto)
else()
	target_compile_definitions(re PUBLIC TSIP_HAS_TLS_SRTP=0)
endif()

# ---------------------------------------------------------------------------
# 2. rem (Creytiv media helper library)
# ---------------------------------------------------------------------------
set(REM_SOURCES
	rem/src/au/au_fmt.c
	rem/src/au/au_util.c
	rem/src/aubuf/aubuf.c
	rem/src/aufile/aufile.c
	rem/src/aufile/wave.c
	rem/src/auresamp/resamp.c
	rem/src/autone/tone.c
	rem/src/fir/fir.c
	rem/src/g711/g711.c
)

add_library(rem STATIC ${REM_SOURCES})
target_include_directories(rem PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/rem/include)
target_link_libraries(rem PUBLIC re)

# ---------------------------------------------------------------------------
# 2b. g722 (Public domain G.722 wideband codec)
# ---------------------------------------------------------------------------
add_library(g722 STATIC
	g722/g722_decode.c
	g722/g722_encode.c
)
target_include_directories(g722 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/g722)

# ---------------------------------------------------------------------------
# 3. baresip_core (Minimal SIP UA + G.711/G.722 + audio + stun + presence + dialog_info)
# ---------------------------------------------------------------------------
set(BARESIP_CORE_SOURCES
	baresip/src/account.c
	baresip/src/aucodec.c
	baresip/src/audio.c
	baresip/src/aufilt.c
	baresip/src/auplay.c
	baresip/src/ausrc.c
	baresip/src/call.c
	baresip/src/cmd.c
	baresip/src/conf.c
	baresip/src/config.c
	baresip/src/contact.c
	baresip/src/dtmf.c
	baresip/src/mctrl.c
	baresip/src/menc.c
	baresip/src/message.c
	baresip/src/mnat.c
	baresip/src/module.c
	baresip/src/net.c
	baresip/src/paging_tx.c
	baresip/src/play.c
	baresip/src/reg.c
	baresip/src/rtpkeep.c
	baresip/src/sdp.c
	baresip/src/sipreq.c
	baresip/src/stream.c
	baresip/src/tone_generator.c
	baresip/src/ua.c
	baresip/modules/g711/g711.c
	baresip/modules/g722/g722.c
	baresip/modules/nullaudio/nullaudio.c
	baresip/modules/nullaudio/nullaudio_play.c
	baresip/modules/nullaudio/nullaudio_src.c
	baresip/modules/stun/stun.c
	baresip/modules/presence/notifier.c
	baresip/modules/presence/presence.c
	baresip/modules/presence/subscriber.c
	baresip/modules/dialog_info/dialog_info.c
	baresip/modules/dialog_info/dialog_info_notifier.c
	baresip/modules/dialog_info/dialog_info_subscriber.c
)

if(TSIP_USE_TLS_SRTP)
	list(APPEND BARESIP_CORE_SOURCES
		baresip/modules/srtp/sdes.c
		baresip/modules/srtp/srtp_srtp.c
	)
endif()

if(WIN32)
	list(APPEND BARESIP_CORE_SOURCES
		baresip/modules/wasapi/wasapi.cpp
		baresip/modules/wasapi/wasapi_play.cpp
		baresip/modules/wasapi/wasapi_src.cpp
	)
endif()

add_library(baresip_core STATIC ${BARESIP_CORE_SOURCES})
target_include_directories(baresip_core
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/include
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/src
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/dialog_info
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/presence
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/nullaudio
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/wasapi
)
target_compile_definitions(baresip_core PUBLIC STATIC)
if(WIN32)
	target_compile_definitions(baresip_core PUBLIC WIN32)
	set_source_files_properties(
		baresip/modules/wasapi/wasapi.cpp
		baresip/modules/wasapi/wasapi_play.cpp
		baresip/modules/wasapi/wasapi_src.cpp
		PROPERTIES COMPILE_DEFINITIONS "HAVE_INTTYPES_H=1;HAVE_STDBOOL_H=1;ssize_t=intptr_t;__ssize_t_defined=1"
	)
	target_link_libraries(baresip_core PUBLIC ole32)
endif()
target_link_libraries(baresip_core PUBLIC re rem g722)
if(TSIP_USE_TLS_SRTP)
	target_compile_definitions(baresip_core PUBLIC USE_OPENSSL USE_TLS TSIP_HAS_TLS_SRTP=1)
else()
	target_compile_definitions(baresip_core PUBLIC TSIP_HAS_TLS_SRTP=0)
endif()

# ---------------------------------------------------------------------------
# 4. tsip_core (VCL-free C/C++ SIP core library)
# ---------------------------------------------------------------------------
set(TSIP_CORE_SOURCES
	tsip_core/src/tsip_core.cpp
	tsip_core/src/tsip_core_static.c
)
if(WIN32)
	list(APPEND TSIP_CORE_SOURCES tsip_core/src/re_msvc_compat.c)
endif()

add_library(tsip_core STATIC ${TSIP_CORE_SOURCES})
target_include_directories(tsip_core
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_core/include
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/dialog_info
		${CMAKE_CURRENT_SOURCE_DIR}/baresip/modules/presence
)
target_link_libraries(tsip_core PUBLIC baresip_core re rem)

# ---------------------------------------------------------------------------
# 5. tsip_core_test (Console test harness)
# ---------------------------------------------------------------------------
add_executable(tsip_core_test
	tsip_core_test/main.cpp
)
target_link_libraries(tsip_core_test PRIVATE tsip_core)

enable_testing()
add_executable(tsip_core_unit_tests
	tsip_core_test/unit_tests.cpp
)
target_link_libraries(tsip_core_unit_tests PRIVATE tsip_core)
if(WIN32)
	target_link_libraries(tsip_core_unit_tests PRIVATE psapi)
endif()
add_test(NAME tsip_core_smoke COMMAND tsip_core_test --smoke)
add_test(NAME tsip_core_unit_tests COMMAND tsip_core_unit_tests)

if(WIN32)
	add_executable(tsip_winui_audio_tests
		tsip_core_test/windows_audio_tests.cpp
		tsip_winui/WindowsAudioManager.cpp
	)
	target_include_directories(tsip_winui_audio_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tsip_winui)
	target_link_libraries(tsip_winui_audio_tests PRIVATE ole32)
	add_test(NAME tsip_winui_audio_tests COMMAND tsip_winui_audio_tests)

	add_executable(tsip_winui_blf_tests
		tsip_core_test/blf_config_tests.cpp
	)
	target_include_directories(tsip_winui_blf_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tsip_winui)
	add_test(NAME tsip_winui_blf_tests COMMAND tsip_winui_blf_tests)

	add_executable(tsip_winui_sound_tests
		tsip_core_test/phone_sound_tests.cpp
		tsip_winui/PhoneSoundManager.cpp
	)
	target_include_directories(tsip_winui_sound_tests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_winui
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_core/include
	)
	target_link_libraries(tsip_winui_sound_tests PRIVATE ole32)
	add_test(NAME tsip_winui_sound_tests COMMAND tsip_winui_sound_tests)

	add_executable(tsip_winui_phonebook_history_tests
		tsip_core_test/phonebook_history_tests.cpp
		tsip_winui/WindowsCredentialStore.cpp
	)
	target_include_directories(tsip_winui_phonebook_history_tests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_winui
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_core/include
	)
	target_link_libraries(tsip_winui_phonebook_history_tests PRIVATE advapi32)
	add_test(NAME tsip_winui_phonebook_history_tests COMMAND tsip_winui_phonebook_history_tests)

	add_executable(tsip_winui_security_tests
		tsip_core_test/security_resilience_tests.cpp
		tsip_winui/WindowsCredentialStore.cpp
		tsip_winui/WindowsAudioManager.cpp
		tsip_winui/NetworkMonitor.cpp
	)
	target_include_directories(tsip_winui_security_tests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_winui
		${CMAKE_CURRENT_SOURCE_DIR}/tsip_core/include
	)
	target_link_libraries(tsip_winui_security_tests PRIVATE advapi32 ole32 iphlpapi ws2_32)
	add_test(NAME tsip_winui_security_tests COMMAND tsip_winui_security_tests)

	if(TSIP_USE_TLS_SRTP)
		set(_openssl_bin_dir "C:/Program Files/OpenSSL-Win64/bin")
		foreach(_tgt tsip_core_test tsip_core_unit_tests)
			add_custom_command(TARGET ${_tgt} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${_openssl_bin_dir}/libssl-4-x64.dll"
					"$<TARGET_FILE_DIR:${_tgt}>/libssl-4-x64.dll"
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${_openssl_bin_dir}/libcrypto-4-x64.dll"
					"$<TARGET_FILE_DIR:${_tgt}>/libcrypto-4-x64.dll"
			)
		endforeach()
	endif()
endif()
