// Windows sabitlerinin adları: hangi API'nin hangi parametresi hangi sabit grubundan gelir.
// Değerler tests/sabit_kontrol.py ile Windows SDK başlıklarına karşı doğrulanır.
#include <bit>

#include "helpers.h"
#include "nester/api.h"
#include "nester/debuginfo.h"
#include "nester/overrides.h"

namespace nester {
namespace {

struct Value {
  u64 v;
  const char* name;
};
struct Group {
  const char* id;
  char kind;  // f: bit bayrakları, e: tek değer, m: karışık (alt 4 bit seçim, üstü bayrak)
  std::vector<Value> v;
};

const std::vector<Group>& groups() {
  static const std::vector<Group> g = {
      {"access", 'f', {{0x80000000, "GENERIC_READ"}, {0x40000000, "GENERIC_WRITE"}, {0x20000000, "GENERIC_EXECUTE"}, {0x10000000, "GENERIC_ALL"}, {0x1F01FF, "FILE_ALL_ACCESS"}, {0x100000, "SYNCHRONIZE"}, {0x10000, "DELETE"}, {0x20000, "READ_CONTROL"}, {0x40000, "WRITE_DAC"}, {0x80, "FILE_READ_ATTRIBUTES"}, {0x100, "FILE_WRITE_ATTRIBUTES"}, {1, "FILE_READ_DATA"}, {2, "FILE_WRITE_DATA"}, {4, "FILE_APPEND_DATA"}}},
      {"result", 'e', {{0x80004001, "E_NOTIMPL"}, {0x80004002, "E_NOINTERFACE"}, {0x80004003, "E_POINTER"}, {0x80004004, "E_ABORT"}, {0x80004005, "E_FAIL"}, {0x8000FFFF, "E_UNEXPECTED"}, {0x80070005, "E_ACCESSDENIED"}, {0x80070006, "E_HANDLE"}, {0x8007000E, "E_OUTOFMEMORY"}, {0x80070057, "E_INVALIDARG"}, {0x8000000A, "E_PENDING"}, {0x8000000B, "E_BOUNDS"}, {0x80040110, "CLASS_E_NOAGGREGATION"}, {0x80040111, "CLASS_E_CLASSNOTAVAILABLE"}, {0x80040154, "REGDB_E_CLASSNOTREG"}, {0x800401F0, "CO_E_NOTINITIALIZED"}, {0x800401F3, "CO_E_CLASSSTRING"}, {0x80010106, "RPC_E_CHANGED_MODE"}, {0x80010108, "RPC_E_DISCONNECTED"}, {0x8001010E, "RPC_E_WRONG_THREAD"}, {0x80010119, "RPC_E_TOO_LATE"}, {0x80020003, "DISP_E_MEMBERNOTFOUND"}, {0x80020004, "DISP_E_PARAMNOTFOUND"}, {0x80020005, "DISP_E_TYPEMISMATCH"}, {0x80020006, "DISP_E_UNKNOWNNAME"}, {0x80020009, "DISP_E_EXCEPTION"}, {0x8002000A, "DISP_E_OVERFLOW"}, {0x8002000B, "DISP_E_BADINDEX"}, {0x8002000E, "DISP_E_BADPARAMCOUNT"}, {0x80030001, "STG_E_INVALIDFUNCTION"}, {0x80030002, "STG_E_FILENOTFOUND"}, {0x80030005, "STG_E_ACCESSDENIED"}, {0x80030008, "STG_E_INSUFFICIENTMEMORY"}, {0x80030009, "STG_E_INVALIDPOINTER"}, {0x80030057, "STG_E_INVALIDPARAMETER"}, {0x80030102, "STG_E_REVERTED"}, {0x80040064, "DV_E_FORMATETC"}, {0x80040069, "DV_E_TYMED"}, {0x8004006A, "DV_E_CLIPFORMAT"}, {0x887A0001, "DXGI_ERROR_INVALID_CALL"}, {0x887A0002, "DXGI_ERROR_NOT_FOUND"}, {0x887A0004, "DXGI_ERROR_UNSUPPORTED"}, {0x887A0005, "DXGI_ERROR_DEVICE_REMOVED"}, {0x887A0007, "DXGI_ERROR_DEVICE_RESET"}, {0x887A000A, "DXGI_ERROR_WAS_STILL_DRAWING"},
                        {0xC0000001, "STATUS_UNSUCCESSFUL"}, {0xC0000002, "STATUS_NOT_IMPLEMENTED"}, {0xC0000004, "STATUS_INFO_LENGTH_MISMATCH"}, {0xC0000005, "STATUS_ACCESS_VIOLATION"}, {0xC0000006, "STATUS_IN_PAGE_ERROR"}, {0xC0000008, "STATUS_INVALID_HANDLE"}, {0xC000000D, "STATUS_INVALID_PARAMETER"}, {0xC0000017, "STATUS_NO_MEMORY"}, {0xC000001D, "STATUS_ILLEGAL_INSTRUCTION"}, {0xC0000022, "STATUS_ACCESS_DENIED"}, {0xC0000023, "STATUS_BUFFER_TOO_SMALL"}, {0xC0000025, "STATUS_NONCONTINUABLE_EXCEPTION"}, {0xC0000034, "STATUS_OBJECT_NAME_NOT_FOUND"}, {0xC0000035, "STATUS_OBJECT_NAME_COLLISION"}, {0xC000008C, "STATUS_ARRAY_BOUNDS_EXCEEDED"}, {0xC000008E, "STATUS_FLOAT_DIVIDE_BY_ZERO"}, {0xC0000090, "STATUS_FLOAT_INVALID_OPERATION"}, {0xC0000091, "STATUS_FLOAT_OVERFLOW"}, {0xC0000094, "STATUS_INTEGER_DIVIDE_BY_ZERO"}, {0xC0000095, "STATUS_INTEGER_OVERFLOW"}, {0xC0000096, "STATUS_PRIVILEGED_INSTRUCTION"}, {0xC000009A, "STATUS_INSUFFICIENT_RESOURCES"}, {0xC00000BB, "STATUS_NOT_SUPPORTED"}, {0xC00000FD, "STATUS_STACK_OVERFLOW"}, {0xC0000135, "STATUS_DLL_NOT_FOUND"}, {0xC0000139, "STATUS_ENTRYPOINT_NOT_FOUND"}, {0xC0000142, "STATUS_DLL_INIT_FAILED"}, {0xC0000225, "STATUS_NOT_FOUND"}, {0xC0000374, "STATUS_HEAP_CORRUPTION"}, {0xC0000409, "STATUS_STACK_BUFFER_OVERRUN"}, {0xC0000417, "STATUS_INVALID_CRUNTIME_PARAMETER"}, {0xC0000420, "STATUS_ASSERTION_FAILURE"}}},
      {"share", 'f', {{1, "FILE_SHARE_READ"}, {2, "FILE_SHARE_WRITE"}, {4, "FILE_SHARE_DELETE"}}},
      {"create", 'e', {{1, "CREATE_NEW"}, {2, "CREATE_ALWAYS"}, {3, "OPEN_EXISTING"}, {4, "OPEN_ALWAYS"}, {5, "TRUNCATE_EXISTING"}}},
      {"fattr", 'f', {{0x80000000, "FILE_FLAG_WRITE_THROUGH"}, {0x40000000, "FILE_FLAG_OVERLAPPED"}, {0x20000000, "FILE_FLAG_NO_BUFFERING"}, {0x10000000, "FILE_FLAG_RANDOM_ACCESS"}, {0x8000000, "FILE_FLAG_SEQUENTIAL_SCAN"}, {0x4000000, "FILE_FLAG_DELETE_ON_CLOSE"}, {0x2000000, "FILE_FLAG_BACKUP_SEMANTICS"}, {0x200000, "FILE_FLAG_OPEN_REPARSE_POINT"}, {1, "FILE_ATTRIBUTE_READONLY"}, {2, "FILE_ATTRIBUTE_HIDDEN"}, {4, "FILE_ATTRIBUTE_SYSTEM"}, {0x10, "FILE_ATTRIBUTE_DIRECTORY"}, {0x20, "FILE_ATTRIBUTE_ARCHIVE"}, {0x80, "FILE_ATTRIBUTE_NORMAL"}, {0x100, "FILE_ATTRIBUTE_TEMPORARY"}, {0x2000, "FILE_ATTRIBUTE_NOT_CONTENT_INDEXED"}, {0x4000, "FILE_ATTRIBUTE_ENCRYPTED"}}},
      {"page", 'f', {{1, "PAGE_NOACCESS"}, {2, "PAGE_READONLY"}, {4, "PAGE_READWRITE"}, {8, "PAGE_WRITECOPY"}, {0x10, "PAGE_EXECUTE"}, {0x20, "PAGE_EXECUTE_READ"}, {0x40, "PAGE_EXECUTE_READWRITE"}, {0x80, "PAGE_EXECUTE_WRITECOPY"}, {0x100, "PAGE_GUARD"}, {0x200, "PAGE_NOCACHE"}, {0x400, "PAGE_WRITECOMBINE"}, {0x1000000, "SEC_IMAGE"}, {0x4000000, "SEC_RESERVE"}, {0x8000000, "SEC_COMMIT"}}},
      {"alloc", 'f', {{0x1000, "MEM_COMMIT"}, {0x2000, "MEM_RESERVE"}, {0x80000, "MEM_RESET"}, {0x100000, "MEM_TOP_DOWN"}, {0x200000, "MEM_WRITE_WATCH"}, {0x400000, "MEM_PHYSICAL"}, {0x20000000, "MEM_LARGE_PAGES"}}},
      {"free", 'f', {{0x4000, "MEM_DECOMMIT"}, {0x8000, "MEM_RELEASE"}}},
      {"process", 'f', {{0x1FFFFF, "PROCESS_ALL_ACCESS"}, {1, "PROCESS_TERMINATE"}, {2, "PROCESS_CREATE_THREAD"}, {8, "PROCESS_VM_OPERATION"}, {0x10, "PROCESS_VM_READ"}, {0x20, "PROCESS_VM_WRITE"}, {0x40, "PROCESS_DUP_HANDLE"}, {0x80, "PROCESS_CREATE_PROCESS"}, {0x100, "PROCESS_SET_QUOTA"}, {0x200, "PROCESS_SET_INFORMATION"}, {0x400, "PROCESS_QUERY_INFORMATION"}, {0x800, "PROCESS_SUSPEND_RESUME"}, {0x1000, "PROCESS_QUERY_LIMITED_INFORMATION"}, {0x100000, "SYNCHRONIZE"}}},
      {"thread", 'f', {{0x1FFFFF, "THREAD_ALL_ACCESS"}, {1, "THREAD_TERMINATE"}, {2, "THREAD_SUSPEND_RESUME"}, {8, "THREAD_GET_CONTEXT"}, {0x10, "THREAD_SET_CONTEXT"}, {0x20, "THREAD_SET_INFORMATION"}, {0x40, "THREAD_QUERY_INFORMATION"}, {0x80, "THREAD_SET_THREAD_TOKEN"}, {0x100, "THREAD_IMPERSONATE"}, {0x100000, "SYNCHRONIZE"}}},
      {"newproc", 'f', {{1, "DEBUG_PROCESS"}, {2, "DEBUG_ONLY_THIS_PROCESS"}, {4, "CREATE_SUSPENDED"}, {8, "DETACHED_PROCESS"}, {0x10, "CREATE_NEW_CONSOLE"}, {0x20, "NORMAL_PRIORITY_CLASS"}, {0x40, "IDLE_PRIORITY_CLASS"}, {0x80, "HIGH_PRIORITY_CLASS"}, {0x200, "CREATE_NEW_PROCESS_GROUP"}, {0x400, "CREATE_UNICODE_ENVIRONMENT"}, {0x80000, "EXTENDED_STARTUPINFO_PRESENT"}, {0x1000000, "CREATE_BREAKAWAY_FROM_JOB"}, {0x8000000, "CREATE_NO_WINDOW"}}},
      {"newthread", 'f', {{4, "CREATE_SUSPENDED"}, {0x10000, "STACK_SIZE_PARAM_IS_A_RESERVATION"}}},
      {"key", 'f', {{0xF003F, "KEY_ALL_ACCESS"}, {0x20019, "KEY_READ"}, {0x20006, "KEY_WRITE"}, {1, "KEY_QUERY_VALUE"}, {2, "KEY_SET_VALUE"}, {4, "KEY_CREATE_SUB_KEY"}, {8, "KEY_ENUMERATE_SUB_KEYS"}, {0x10, "KEY_NOTIFY"}, {0x20, "KEY_CREATE_LINK"}, {0x100, "KEY_WOW64_64KEY"}, {0x200, "KEY_WOW64_32KEY"}, {0x10000, "DELETE"}}},
      {"regtype", 'e', {{0, "REG_NONE"}, {1, "REG_SZ"}, {2, "REG_EXPAND_SZ"}, {3, "REG_BINARY"}, {4, "REG_DWORD"}, {5, "REG_DWORD_BIG_ENDIAN"}, {6, "REG_LINK"}, {7, "REG_MULTI_SZ"}, {11, "REG_QWORD"}}},
      {"wait", 'e', {{0xFFFFFFFF, "INFINITE"}}},
      {"heap", 'f', {{1, "HEAP_NO_SERIALIZE"}, {4, "HEAP_GENERATE_EXCEPTIONS"}, {8, "HEAP_ZERO_MEMORY"}, {0x40000, "HEAP_CREATE_ENABLE_EXECUTE"}}},
      {"gmem", 'f', {{2, "GMEM_MOVEABLE"}, {0x40, "GMEM_ZEROINIT"}}},
      {"lmem", 'f', {{2, "LMEM_MOVEABLE"}, {0x40, "LMEM_ZEROINIT"}}},
      {"snap", 'f', {{0xF, "TH32CS_SNAPALL"}, {1, "TH32CS_SNAPHEAPLIST"}, {2, "TH32CS_SNAPPROCESS"}, {4, "TH32CS_SNAPTHREAD"}, {8, "TH32CS_SNAPMODULE"}, {0x10, "TH32CS_SNAPMODULE32"}}},
      {"show", 'e', {{0, "SW_HIDE"}, {1, "SW_SHOWNORMAL"}, {2, "SW_SHOWMINIMIZED"}, {3, "SW_SHOWMAXIMIZED"}, {4, "SW_SHOWNOACTIVATE"}, {5, "SW_SHOW"}, {6, "SW_MINIMIZE"}, {7, "SW_SHOWMINNOACTIVE"}, {8, "SW_SHOWNA"}, {9, "SW_RESTORE"}, {10, "SW_SHOWDEFAULT"}}},
      {"mbox", 'm', {{0, "MB_OK"}, {1, "MB_OKCANCEL"}, {2, "MB_ABORTRETRYIGNORE"}, {3, "MB_YESNOCANCEL"}, {4, "MB_YESNO"}, {5, "MB_RETRYCANCEL"}, {0x40, "MB_ICONINFORMATION"}, {0x30, "MB_ICONWARNING"}, {0x20, "MB_ICONQUESTION"}, {0x10, "MB_ICONERROR"}, {0x100, "MB_DEFBUTTON2"}, {0x1000, "MB_SYSTEMMODAL"}, {0x2000, "MB_TASKMODAL"}, {0x10000, "MB_SETFOREGROUND"}, {0x40000, "MB_TOPMOST"}, {0x200000, "MB_SERVICE_NOTIFICATION"}}},
      {"mboxret", 'e', {{1, "IDOK"}, {2, "IDCANCEL"}, {3, "IDABORT"}, {4, "IDRETRY"}, {5, "IDIGNORE"}, {6, "IDYES"}, {7, "IDNO"}}},
      {"af", 'e', {{0, "AF_UNSPEC"}, {2, "AF_INET"}, {23, "AF_INET6"}}},
      {"sock", 'e', {{1, "SOCK_STREAM"}, {2, "SOCK_DGRAM"}, {3, "SOCK_RAW"}}},
      {"proto", 'e', {{1, "IPPROTO_ICMP"}, {6, "IPPROTO_TCP"}, {17, "IPPROTO_UDP"}, {41, "IPPROTO_IPV6"}, {255, "IPPROTO_RAW"}}},
      {"sol", 'e', {{0xFFFF, "SOL_SOCKET"}, {6, "IPPROTO_TCP"}, {0, "IPPROTO_IP"}}},
      {"so", 'e', {{4, "SO_REUSEADDR"}, {8, "SO_KEEPALIVE"}, {0x20, "SO_BROADCAST"}, {0x80, "SO_LINGER"}, {0x1001, "SO_SNDBUF"}, {0x1002, "SO_RCVBUF"}, {0x1005, "SO_SNDTIMEO"}, {0x1006, "SO_RCVTIMEO"}, {0x1007, "SO_ERROR"}}},
      {"shut", 'e', {{0, "SD_RECEIVE"}, {1, "SD_SEND"}, {2, "SD_BOTH"}}},
      {"std", 'e', {{0xFFFFFFF6, "STD_INPUT_HANDLE"}, {0xFFFFFFF5, "STD_OUTPUT_HANDLE"}, {0xFFFFFFF4, "STD_ERROR_HANDLE"}}},
      {"hook", 'e', {{0xFFFFFFFF, "WH_MSGFILTER"}, {0, "WH_JOURNALRECORD"}, {1, "WH_JOURNALPLAYBACK"}, {2, "WH_KEYBOARD"}, {3, "WH_GETMESSAGE"}, {4, "WH_CALLWNDPROC"}, {5, "WH_CBT"}, {6, "WH_SYSMSGFILTER"}, {7, "WH_MOUSE"}, {9, "WH_DEBUG"}, {10, "WH_SHELL"}, {12, "WH_CALLWNDPROCRET"}, {13, "WH_KEYBOARD_LL"}, {14, "WH_MOUSE_LL"}}},
      {"scm", 'f', {{0xF003F, "SC_MANAGER_ALL_ACCESS"}, {1, "SC_MANAGER_CONNECT"}, {2, "SC_MANAGER_CREATE_SERVICE"}, {4, "SC_MANAGER_ENUMERATE_SERVICE"}, {8, "SC_MANAGER_LOCK"}, {0x10, "SC_MANAGER_QUERY_LOCK_STATUS"}, {0x20, "SC_MANAGER_MODIFY_BOOT_CONFIG"}}},
      {"service", 'f', {{0xF01FF, "SERVICE_ALL_ACCESS"}, {1, "SERVICE_QUERY_CONFIG"}, {2, "SERVICE_CHANGE_CONFIG"}, {4, "SERVICE_QUERY_STATUS"}, {8, "SERVICE_ENUMERATE_DEPENDENTS"}, {0x10, "SERVICE_START"}, {0x20, "SERVICE_STOP"}, {0x40, "SERVICE_PAUSE_CONTINUE"}, {0x80, "SERVICE_INTERROGATE"}, {0x100, "SERVICE_USER_DEFINED_CONTROL"}, {0x10000, "DELETE"}}},
      {"svctype", 'f', {{1, "SERVICE_KERNEL_DRIVER"}, {2, "SERVICE_FILE_SYSTEM_DRIVER"}, {0x10, "SERVICE_WIN32_OWN_PROCESS"}, {0x20, "SERVICE_WIN32_SHARE_PROCESS"}, {0x100, "SERVICE_INTERACTIVE_PROCESS"}}},
      {"svcstart", 'e', {{0, "SERVICE_BOOT_START"}, {1, "SERVICE_SYSTEM_START"}, {2, "SERVICE_AUTO_START"}, {3, "SERVICE_DEMAND_START"}, {4, "SERVICE_DISABLED"}}},
      {"svcerr", 'e', {{0, "SERVICE_ERROR_IGNORE"}, {1, "SERVICE_ERROR_NORMAL"}, {2, "SERVICE_ERROR_SEVERE"}, {3, "SERVICE_ERROR_CRITICAL"}}},
      {"svcctl", 'e', {{1, "SERVICE_CONTROL_STOP"}, {2, "SERVICE_CONTROL_PAUSE"}, {3, "SERVICE_CONTROL_CONTINUE"}, {4, "SERVICE_CONTROL_INTERROGATE"}, {5, "SERVICE_CONTROL_SHUTDOWN"}}},
      {"prov", 'e', {{1, "PROV_RSA_FULL"}, {12, "PROV_RSA_SCHANNEL"}, {13, "PROV_DSS_DH"}, {24, "PROV_RSA_AES"}}},
      {"cryptctx", 'f', {{0xF0000000, "CRYPT_VERIFYCONTEXT"}, {8, "CRYPT_NEWKEYSET"}, {0x10, "CRYPT_DELETEKEYSET"}, {0x20, "CRYPT_MACHINE_KEYSET"}, {0x40, "CRYPT_SILENT"}}},
      {"calg", 'e', {{0x8001, "CALG_MD2"}, {0x8002, "CALG_MD4"}, {0x8003, "CALG_MD5"}, {0x8004, "CALG_SHA1"}, {0x8009, "CALG_HMAC"}, {0x800C, "CALG_SHA_256"}, {0x800D, "CALG_SHA_384"}, {0x800E, "CALG_SHA_512"}, {0x6601, "CALG_DES"}, {0x6602, "CALG_RC2"}, {0x6603, "CALG_3DES"}, {0x6609, "CALG_3DES_112"}, {0x660E, "CALG_AES_128"}, {0x660F, "CALG_AES_192"}, {0x6610, "CALG_AES_256"}, {0x6611, "CALG_AES"}, {0x6801, "CALG_RC4"}, {0x2400, "CALG_RSA_SIGN"}, {0xA400, "CALG_RSA_KEYX"}}},
      {"hashparam", 'e', {{1, "HP_ALGID"}, {2, "HP_HASHVAL"}, {4, "HP_HASHSIZE"}}},
      {"inetopen", 'e', {{0, "INTERNET_OPEN_TYPE_PRECONFIG"}, {1, "INTERNET_OPEN_TYPE_DIRECT"}, {3, "INTERNET_OPEN_TYPE_PROXY"}}},
      {"inetflag", 'f', {{0x80000000, "INTERNET_FLAG_RELOAD"}, {0x4000000, "INTERNET_FLAG_NO_CACHE_WRITE"}, {0x2000000, "INTERNET_FLAG_MAKE_PERSISTENT"}, {0x800000, "INTERNET_FLAG_SECURE"}, {0x400000, "INTERNET_FLAG_KEEP_CONNECTION"}, {0x200000, "INTERNET_FLAG_NO_AUTO_REDIRECT"}, {0x100000, "INTERNET_FLAG_READ_PREFETCH"}, {0x80000, "INTERNET_FLAG_NO_COOKIES"}, {0x40000, "INTERNET_FLAG_NO_AUTH"}, {0x2000, "INTERNET_FLAG_IGNORE_CERT_DATE_INVALID"}, {0x1000, "INTERNET_FLAG_IGNORE_CERT_CN_INVALID"}, {0x200, "INTERNET_FLAG_NO_UI"}, {0x100, "INTERNET_FLAG_PRAGMA_NOCACHE"}}},
      {"inetsvc", 'e', {{1, "INTERNET_SERVICE_FTP"}, {3, "INTERNET_SERVICE_HTTP"}}},
      {"port", 'e', {{21, "INTERNET_DEFAULT_FTP_PORT"}, {80, "INTERNET_DEFAULT_HTTP_PORT"}, {443, "INTERNET_DEFAULT_HTTPS_PORT"}}},
      {"seek", 'e', {{0, "FILE_BEGIN"}, {1, "FILE_CURRENT"}, {2, "FILE_END"}}},
      {"cseek", 'e', {{0, "SEEK_SET"}, {1, "SEEK_CUR"}, {2, "SEEK_END"}}},
      {"move", 'f', {{1, "MOVEFILE_REPLACE_EXISTING"}, {2, "MOVEFILE_COPY_ALLOWED"}, {4, "MOVEFILE_DELAY_UNTIL_REBOOT"}, {8, "MOVEFILE_WRITE_THROUGH"}}},
      {"view", 'f', {{0xF001F, "FILE_MAP_ALL_ACCESS"}, {1, "FILE_MAP_COPY"}, {2, "FILE_MAP_WRITE"}, {4, "FILE_MAP_READ"}, {0x20, "FILE_MAP_EXECUTE"}}},
      {"token", 'f', {{0xF01FF, "TOKEN_ALL_ACCESS"}, {0x20008, "TOKEN_READ"}, {1, "TOKEN_ASSIGN_PRIMARY"}, {2, "TOKEN_DUPLICATE"}, {4, "TOKEN_IMPERSONATE"}, {8, "TOKEN_QUERY"}, {0x10, "TOKEN_QUERY_SOURCE"}, {0x20, "TOKEN_ADJUST_PRIVILEGES"}, {0x40, "TOKEN_ADJUST_GROUPS"}, {0x80, "TOKEN_ADJUST_DEFAULT"}, {0x100, "TOKEN_ADJUST_SESSIONID"}}},
      {"tokenclass", 'e', {{1, "TokenUser"}, {2, "TokenGroups"}, {3, "TokenPrivileges"}, {18, "TokenElevationType"}, {19, "TokenLinkedToken"}, {20, "TokenElevation"}, {25, "TokenIntegrityLevel"}}},
      {"loadlib", 'f', {{1, "DONT_RESOLVE_DLL_REFERENCES"}, {2, "LOAD_LIBRARY_AS_DATAFILE"}, {8, "LOAD_WITH_ALTERED_SEARCH_PATH"}, {0x20, "LOAD_LIBRARY_AS_IMAGE_RESOURCE"}, {0x40, "LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE"}, {0x100, "LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR"}, {0x200, "LOAD_LIBRARY_SEARCH_APPLICATION_DIR"}, {0x400, "LOAD_LIBRARY_SEARCH_USER_DIRS"}, {0x800, "LOAD_LIBRARY_SEARCH_SYSTEM32"}, {0x1000, "LOAD_LIBRARY_SEARCH_DEFAULT_DIRS"}}},
      {"modflag", 'f', {{1, "GET_MODULE_HANDLE_EX_FLAG_PIN"}, {2, "GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT"}, {4, "GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS"}}},
      {"metric", 'e', {{0, "SM_CXSCREEN"}, {1, "SM_CYSCREEN"}, {19, "SM_MOUSEPRESENT"}, {43, "SM_CMOUSEBUTTONS"}, {67, "SM_CLEANBOOT"}, {76, "SM_XVIRTUALSCREEN"}, {77, "SM_YVIRTUALSCREEN"}, {78, "SM_CXVIRTUALSCREEN"}, {79, "SM_CYVIRTUALSCREEN"}, {80, "SM_CMONITORS"}, {0x1000, "SM_REMOTESESSION"}}},
      {"error", 'e', {{0, "ERROR_SUCCESS"}, {1, "ERROR_INVALID_FUNCTION"}, {2, "ERROR_FILE_NOT_FOUND"}, {3, "ERROR_PATH_NOT_FOUND"}, {5, "ERROR_ACCESS_DENIED"}, {6, "ERROR_INVALID_HANDLE"}, {8, "ERROR_NOT_ENOUGH_MEMORY"}, {18, "ERROR_NO_MORE_FILES"}, {32, "ERROR_SHARING_VIOLATION"}, {38, "ERROR_HANDLE_EOF"}, {80, "ERROR_FILE_EXISTS"}, {87, "ERROR_INVALID_PARAMETER"}, {109, "ERROR_BROKEN_PIPE"}, {122, "ERROR_INSUFFICIENT_BUFFER"}, {126, "ERROR_MOD_NOT_FOUND"}, {127, "ERROR_PROC_NOT_FOUND"}, {183, "ERROR_ALREADY_EXISTS"}, {231, "ERROR_PIPE_BUSY"}, {234, "ERROR_MORE_DATA"}, {259, "ERROR_NO_MORE_ITEMS"}, {535, "ERROR_PIPE_CONNECTED"}, {995, "ERROR_OPERATION_ABORTED"}, {997, "ERROR_IO_PENDING"}, {1056, "ERROR_SERVICE_ALREADY_RUNNING"}, {1060, "ERROR_SERVICE_DOES_NOT_EXIST"}, {1062, "ERROR_SERVICE_NOT_ACTIVE"}, {1073, "ERROR_SERVICE_EXISTS"}, {1168, "ERROR_NOT_FOUND"}, {1300, "ERROR_NOT_ALL_ASSIGNED"}}},
      {"wsaerr", 'e', {{0, "ERROR_SUCCESS"}, {10035, "WSAEWOULDBLOCK"}, {10036, "WSAEINPROGRESS"}, {10048, "WSAEADDRINUSE"}, {10053, "WSAECONNABORTED"}, {10054, "WSAECONNRESET"}, {10056, "WSAEISCONN"}, {10060, "WSAETIMEDOUT"}, {10061, "WSAECONNREFUSED"}, {997, "WSA_IO_PENDING"}}},
      {"waitret", 'e', {{0, "WAIT_OBJECT_0"}, {0x80, "WAIT_ABANDONED"}, {0x102, "WAIT_TIMEOUT"}, {0xFFFFFFFF, "WAIT_FAILED"}}},
      {"fattrret", 'e', {{0xFFFFFFFF, "INVALID_FILE_ATTRIBUTES"}}},
      {"drive", 'e', {{0, "DRIVE_UNKNOWN"}, {1, "DRIVE_NO_ROOT_DIR"}, {2, "DRIVE_REMOVABLE"}, {3, "DRIVE_FIXED"}, {4, "DRIVE_REMOTE"}, {5, "DRIVE_CDROM"}, {6, "DRIVE_RAMDISK"}}},
      {"procinfo", 'e', {{0, "ProcessBasicInformation"}, {7, "ProcessDebugPort"}, {26, "ProcessWow64Information"}, {27, "ProcessImageFileName"}, {29, "ProcessBreakOnTermination"}, {30, "ProcessDebugObjectHandle"}, {31, "ProcessDebugFlags"}}},
      {"threadinfo", 'e', {{0, "ThreadBasicInformation"}, {9, "ThreadQuerySetWin32StartAddress"}, {17, "ThreadHideFromDebugger"}}},
      {"sysinfo", 'e', {{0, "SystemBasicInformation"}, {5, "SystemProcessInformation"}, {11, "SystemModuleInformation"}, {16, "SystemHandleInformation"}, {35, "SystemKernelDebuggerInformation"}, {64, "SystemExtendedHandleInformation"}, {76, "SystemFirmwareTableInformation"}}},
      {"msg", 'e', {{1, "WM_CREATE"}, {2, "WM_DESTROY"}, {3, "WM_MOVE"}, {5, "WM_SIZE"}, {6, "WM_ACTIVATE"}, {7, "WM_SETFOCUS"}, {8, "WM_KILLFOCUS"}, {0xA, "WM_ENABLE"}, {0xC, "WM_SETTEXT"}, {0xD, "WM_GETTEXT"}, {0xE, "WM_GETTEXTLENGTH"}, {0xF, "WM_PAINT"}, {0x10, "WM_CLOSE"}, {0x11, "WM_QUERYENDSESSION"}, {0x12, "WM_QUIT"}, {0x14, "WM_ERASEBKGND"}, {0x16, "WM_ENDSESSION"}, {0x18, "WM_SHOWWINDOW"}, {0x1A, "WM_SETTINGCHANGE"}, {0x20, "WM_SETCURSOR"}, {0x24, "WM_GETMINMAXINFO"}, {0x30, "WM_SETFONT"}, {0x46, "WM_WINDOWPOSCHANGING"}, {0x47, "WM_WINDOWPOSCHANGED"}, {0x4A, "WM_COPYDATA"}, {0x4E, "WM_NOTIFY"}, {0x7B, "WM_CONTEXTMENU"}, {0x80, "WM_SETICON"}, {0x81, "WM_NCCREATE"}, {0x82, "WM_NCDESTROY"}, {0x84, "WM_NCHITTEST"}, {0x85, "WM_NCPAINT"}, {0xFF, "WM_INPUT"}, {0x100, "WM_KEYDOWN"}, {0x101, "WM_KEYUP"}, {0x102, "WM_CHAR"}, {0x104, "WM_SYSKEYDOWN"}, {0x105, "WM_SYSKEYUP"}, {0x110, "WM_INITDIALOG"}, {0x111, "WM_COMMAND"}, {0x112, "WM_SYSCOMMAND"}, {0x113, "WM_TIMER"}, {0x114, "WM_HSCROLL"}, {0x115, "WM_VSCROLL"}, {0x200, "WM_MOUSEMOVE"}, {0x201, "WM_LBUTTONDOWN"}, {0x202, "WM_LBUTTONUP"}, {0x203, "WM_LBUTTONDBLCLK"}, {0x204, "WM_RBUTTONDOWN"}, {0x205, "WM_RBUTTONUP"}, {0x20A, "WM_MOUSEWHEEL"}, {0x216, "WM_MOVING"}, {0x219, "WM_DEVICECHANGE"}, {0x2B1, "WM_WTSSESSION_CHANGE"}, {0x302, "WM_PASTE"}, {0x308, "WM_DRAWCLIPBOARD"}, {0x30D, "WM_CHANGECBCHAIN"}, {0x312, "WM_HOTKEY"}, {0x31D, "WM_CLIPBOARDUPDATE"}, {0x400, "WM_USER"}}},
      {"cp", 'e', {{0, "CP_ACP"}, {1, "CP_OEMCP"}, {65000, "CP_UTF7"}, {65001, "CP_UTF8"}}},
      {"csidl", 'e', {{0, "CSIDL_DESKTOP"}, {5, "CSIDL_PERSONAL"}, {7, "CSIDL_STARTUP"}, {0x10, "CSIDL_DESKTOPDIRECTORY"}, {0x18, "CSIDL_COMMON_STARTUP"}, {0x1A, "CSIDL_APPDATA"}, {0x1C, "CSIDL_LOCAL_APPDATA"}, {0x20, "CSIDL_INTERNET_CACHE"}, {0x23, "CSIDL_COMMON_APPDATA"}, {0x24, "CSIDL_WINDOWS"}, {0x25, "CSIDL_SYSTEM"}, {0x26, "CSIDL_PROGRAM_FILES"}, {0x28, "CSIDL_PROFILE"}}},
      {"exitwin", 'f', {{1, "EWX_SHUTDOWN"}, {2, "EWX_REBOOT"}, {4, "EWX_FORCE"}, {8, "EWX_POWEROFF"}, {0x10, "EWX_FORCEIFHUNG"}}},
      {"coinit", 'f', {{2, "COINIT_APARTMENTTHREADED"}, {4, "COINIT_DISABLE_OLE1DDE"}, {8, "COINIT_SPEED_OVER_MEMORY"}}},
      {"clsctx", 'f', {{1, "CLSCTX_INPROC_SERVER"}, {2, "CLSCTX_INPROC_HANDLER"}, {4, "CLSCTX_LOCAL_SERVER"}, {0x10, "CLSCTX_REMOTE_SERVER"}}},
      {"dup", 'f', {{1, "DUPLICATE_CLOSE_SOURCE"}, {2, "DUPLICATE_SAME_ACCESS"}}},
      {"errmode", 'f', {{1, "SEM_FAILCRITICALERRORS"}, {2, "SEM_NOGPFAULTERRORBOX"}, {4, "SEM_NOALIGNMENTFAULTEXCEPT"}, {0x8000, "SEM_NOOPENFILEERRORBOX"}}},
      {"fmtmsg", 'f', {{0x100, "FORMAT_MESSAGE_ALLOCATE_BUFFER"}, {0x200, "FORMAT_MESSAGE_IGNORE_INSERTS"}, {0x400, "FORMAT_MESSAGE_FROM_STRING"}, {0x800, "FORMAT_MESSAGE_FROM_HMODULE"}, {0x1000, "FORMAT_MESSAGE_FROM_SYSTEM"}, {0x2000, "FORMAT_MESSAGE_ARGUMENT_ARRAY"}}},
      {"gwl", 'e', {{0xFFFFFFFC, "GWLP_WNDPROC"}, {0xFFFFFFFA, "GWLP_HINSTANCE"}, {0xFFFFFFF4, "GWLP_ID"}, {0xFFFFFFF0, "GWL_STYLE"}, {0xFFFFFFEC, "GWL_EXSTYLE"}, {0xFFFFFFEB, "GWLP_USERDATA"}}},
      {"style", 'f', {{0xCF0000, "WS_OVERLAPPEDWINDOW"}, {0x80000000, "WS_POPUP"}, {0x40000000, "WS_CHILD"}, {0x20000000, "WS_MINIMIZE"}, {0x10000000, "WS_VISIBLE"}, {0x8000000, "WS_DISABLED"}, {0x4000000, "WS_CLIPSIBLINGS"}, {0x2000000, "WS_CLIPCHILDREN"}, {0xC00000, "WS_CAPTION"}, {0x800000, "WS_BORDER"}, {0x200000, "WS_VSCROLL"}, {0x100000, "WS_HSCROLL"}, {0x80000, "WS_SYSMENU"}, {0x40000, "WS_THICKFRAME"}, {0x20000, "WS_MINIMIZEBOX"}, {0x10000, "WS_MAXIMIZEBOX"}}},
      {"exstyle", 'f', {{8, "WS_EX_TOPMOST"}, {0x20, "WS_EX_TRANSPARENT"}, {0x80, "WS_EX_TOOLWINDOW"}, {0x100, "WS_EX_WINDOWEDGE"}, {0x200, "WS_EX_CLIENTEDGE"}, {0x40000, "WS_EX_APPWINDOW"}, {0x80000, "WS_EX_LAYERED"}, {0x8000000, "WS_EX_NOACTIVATE"}}},
      {"cwpos", 'e', {{0x80000000, "CW_USEDEFAULT"}}},
      {"swp", 'f', {{1, "SWP_NOSIZE"}, {2, "SWP_NOMOVE"}, {4, "SWP_NOZORDER"}, {8, "SWP_NOREDRAW"}, {0x10, "SWP_NOACTIVATE"}, {0x20, "SWP_FRAMECHANGED"}, {0x40, "SWP_SHOWWINDOW"}, {0x80, "SWP_HIDEWINDOW"}}},
      {"rop", 'f', {{0xCC0020, "SRCCOPY"}, {0x40000000, "CAPTUREBLT"}}},
      {"pipeopen", 'f', {{3, "PIPE_ACCESS_DUPLEX"}, {1, "PIPE_ACCESS_INBOUND"}, {2, "PIPE_ACCESS_OUTBOUND"}, {0x40000000, "FILE_FLAG_OVERLAPPED"}, {0x80000, "FILE_FLAG_FIRST_PIPE_INSTANCE"}}},
      {"pipemode", 'f', {{4, "PIPE_TYPE_MESSAGE"}, {2, "PIPE_READMODE_MESSAGE"}, {1, "PIPE_NOWAIT"}, {8, "PIPE_REJECT_REMOTE_CLIENTS"}}},
      {"vk", 'e', {{1, "VK_LBUTTON"}, {2, "VK_RBUTTON"}, {8, "VK_BACK"}, {9, "VK_TAB"}, {0xD, "VK_RETURN"}, {0x10, "VK_SHIFT"}, {0x11, "VK_CONTROL"}, {0x12, "VK_MENU"}, {0x14, "VK_CAPITAL"}, {0x1B, "VK_ESCAPE"}, {0x20, "VK_SPACE"}, {0x25, "VK_LEFT"}, {0x26, "VK_UP"}, {0x27, "VK_RIGHT"}, {0x28, "VK_DOWN"}, {0x2C, "VK_SNAPSHOT"}, {0x2D, "VK_INSERT"}, {0x2E, "VK_DELETE"}, {0x5B, "VK_LWIN"}, {0x5C, "VK_RWIN"}, {0x70, "VK_F1"}, {0x71, "VK_F2"}, {0x72, "VK_F3"}, {0x73, "VK_F4"}, {0x74, "VK_F5"}, {0x7B, "VK_F12"}, {0x90, "VK_NUMLOCK"}, {0xA0, "VK_LSHIFT"}, {0xA1, "VK_RSHIFT"}, {0xA2, "VK_LCONTROL"}, {0xA3, "VK_RCONTROL"}}},
      {"feature", 'e', {{0, "PF_FLOATING_POINT_PRECISION_ERRATA"}, {6, "PF_XMMI_INSTRUCTIONS_AVAILABLE"}, {10, "PF_XMMI64_INSTRUCTIONS_AVAILABLE"}, {23, "PF_FASTFAIL_AVAILABLE"}}},
      {"certenc", 'f', {{1, "X509_ASN_ENCODING"}, {0x10000, "PKCS_7_ASN_ENCODING"}}},
      {"cryptstr", 'm', {{0, "CRYPT_STRING_BASE64HEADER"}, {1, "CRYPT_STRING_BASE64"}, {2, "CRYPT_STRING_BINARY"}, {4, "CRYPT_STRING_HEX"}, {5, "CRYPT_STRING_HEXASCII"}, {12, "CRYPT_STRING_HEXRAW"}, {0x40000000, "CRYPT_STRING_NOCRLF"}}},
      {"startf", 'f', {{1, "STARTF_USESHOWWINDOW"}, {2, "STARTF_USESIZE"}, {4, "STARTF_USEPOSITION"}, {8, "STARTF_USECOUNTCHARS"}, {0x10, "STARTF_USEFILLATTRIBUTE"}, {0x40, "STARTF_FORCEONFEEDBACK"}, {0x80, "STARTF_FORCEOFFFEEDBACK"}, {0x100, "STARTF_USESTDHANDLES"}, {0x200, "STARTF_USEHOTKEY"}}},
      {"seemask", 'f', {{0x40, "SEE_MASK_NOCLOSEPROCESS"}, {0x100, "SEE_MASK_NOASYNC"}, {0x400, "SEE_MASK_FLAG_NO_UI"}, {0x8000, "SEE_MASK_NO_CONSOLE"}, {4, "SEE_MASK_IDLIST"}, {0xC, "SEE_MASK_INVOKEIDLIST"}, {0x4000, "SEE_MASK_UNICODE"}}},
      {"clsstyle", 'f', {{1, "CS_VREDRAW"}, {2, "CS_HREDRAW"}, {8, "CS_DBLCLKS"}, {0x20, "CS_OWNDC"}, {0x40, "CS_CLASSDC"}, {0x80, "CS_PARENTDC"}, {0x200, "CS_NOCLOSE"}, {0x800, "CS_SAVEBITS"}, {0x4000, "CS_GLOBALCLASS"}, {0x20000, "CS_DROPSHADOW"}}},
      {"priv", 'f', {{1, "SE_PRIVILEGE_ENABLED_BY_DEFAULT"}, {2, "SE_PRIVILEGE_ENABLED"}, {4, "SE_PRIVILEGE_REMOVED"}}},
      {"memstate", 'e', {{0x1000, "MEM_COMMIT"}, {0x2000, "MEM_RESERVE"}, {0x10000, "MEM_FREE"}}},
      {"memtype", 'e', {{0x1000000, "MEM_IMAGE"}, {0x40000, "MEM_MAPPED"}, {0x20000, "MEM_PRIVATE"}}},
      {"svcstate", 'e', {{1, "SERVICE_STOPPED"}, {2, "SERVICE_START_PENDING"}, {3, "SERVICE_STOP_PENDING"}, {4, "SERVICE_RUNNING"}, {5, "SERVICE_CONTINUE_PENDING"}, {6, "SERVICE_PAUSE_PENDING"}, {7, "SERVICE_PAUSED"}}},
      {"svcaccept", 'f', {{1, "SERVICE_ACCEPT_STOP"}, {2, "SERVICE_ACCEPT_PAUSE_CONTINUE"}, {4, "SERVICE_ACCEPT_SHUTDOWN"}, {0x40, "SERVICE_ACCEPT_POWEREVENT"}, {0x80, "SERVICE_ACCEPT_SESSIONCHANGE"}}},
      {"input", 'e', {{0, "INPUT_MOUSE"}, {1, "INPUT_KEYBOARD"}, {2, "INPUT_HARDWARE"}}},
      {"keyevent", 'f', {{1, "KEYEVENTF_EXTENDEDKEY"}, {2, "KEYEVENTF_KEYUP"}, {4, "KEYEVENTF_UNICODE"}, {8, "KEYEVENTF_SCANCODE"}}},
      {"mouseevent", 'f', {{1, "MOUSEEVENTF_MOVE"}, {2, "MOUSEEVENTF_LEFTDOWN"}, {4, "MOUSEEVENTF_LEFTUP"}, {8, "MOUSEEVENTF_RIGHTDOWN"}, {0x10, "MOUSEEVENTF_RIGHTUP"}, {0x20, "MOUSEEVENTF_MIDDLEDOWN"}, {0x40, "MOUSEEVENTF_MIDDLEUP"}, {0x800, "MOUSEEVENTF_WHEEL"}, {0x8000, "MOUSEEVENTF_ABSOLUTE"}}},
      {"context", 'e', {{0x10000B, "CONTEXT_FULL"}, {0x10007, "CONTEXT_FULL"}, {0x10001F, "CONTEXT_ALL"}, {0x1003F, "CONTEXT_ALL"}, {0x100010, "CONTEXT_DEBUG_REGISTERS"}, {0x10010, "CONTEXT_DEBUG_REGISTERS"}, {0x100001, "CONTEXT_CONTROL"}, {0x10001, "CONTEXT_CONTROL"}, {0x100002, "CONTEXT_INTEGER"}, {0x10002, "CONTEXT_INTEGER"}}},
      {"exception", 'e', {{0xC0000005, "EXCEPTION_ACCESS_VIOLATION"}, {0x80000001, "EXCEPTION_GUARD_PAGE"}, {0x80000002, "EXCEPTION_DATATYPE_MISALIGNMENT"}, {0x80000003, "EXCEPTION_BREAKPOINT"}, {0x80000004, "EXCEPTION_SINGLE_STEP"}, {0xC0000006, "EXCEPTION_IN_PAGE_ERROR"}, {0xC0000008, "EXCEPTION_INVALID_HANDLE"}, {0xC000001D, "EXCEPTION_ILLEGAL_INSTRUCTION"}, {0xC0000094, "EXCEPTION_INT_DIVIDE_BY_ZERO"}, {0xC0000096, "EXCEPTION_PRIV_INSTRUCTION"}, {0xC00000FD, "EXCEPTION_STACK_OVERFLOW"}}},
      {"dt", 'f', {{1, "DT_CENTER"}, {2, "DT_RIGHT"}, {4, "DT_VCENTER"}, {8, "DT_BOTTOM"}, {0x10, "DT_WORDBREAK"}, {0x20, "DT_SINGLELINE"}, {0x40, "DT_EXPANDTABS"}, {0x100, "DT_NOCLIP"}, {0x400, "DT_CALCRECT"}, {0x800, "DT_NOPREFIX"}, {0x8000, "DT_END_ELLIPSIS"}}},
      {"sockerr", 'e', {{0xFFFFFFFF, "SOCKET_ERROR"}}},
      {"invsock", 'e', {{0xFFFFFFFF, "INVALID_SOCKET"}}},
      {"dosmagic", 'e', {{0x5A4D, "IMAGE_DOS_SIGNATURE"}}},
      {"ntmagic", 'e', {{0x4550, "IMAGE_NT_SIGNATURE"}}},
      {"optmagic", 'e', {{0x10B, "IMAGE_NT_OPTIONAL_HDR32_MAGIC"}, {0x20B, "IMAGE_NT_OPTIONAL_HDR64_MAGIC"}}},
      {"machine", 'e', {{0x14C, "IMAGE_FILE_MACHINE_I386"}, {0x8664, "IMAGE_FILE_MACHINE_AMD64"}, {0xAA64, "IMAGE_FILE_MACHINE_ARM64"}}},
      {"scn", 'f', {{0x20, "IMAGE_SCN_CNT_CODE"}, {0x40, "IMAGE_SCN_CNT_INITIALIZED_DATA"}, {0x80, "IMAGE_SCN_CNT_UNINITIALIZED_DATA"}, {0x2000000, "IMAGE_SCN_MEM_DISCARDABLE"}, {0x4000000, "IMAGE_SCN_MEM_NOT_CACHED"}, {0x8000000, "IMAGE_SCN_MEM_NOT_PAGED"}, {0x10000000, "IMAGE_SCN_MEM_SHARED"}, {0x20000000, "IMAGE_SCN_MEM_EXECUTE"}, {0x40000000, "IMAGE_SCN_MEM_READ"}, {0x80000000, "IMAGE_SCN_MEM_WRITE"}}},
      {"cursor", 'e', {{32512, "IDC_ARROW"}, {32513, "IDC_IBEAM"}, {32514, "IDC_WAIT"}, {32515, "IDC_CROSS"}, {32649, "IDC_HAND"}, {32650, "IDC_APPSTARTING"}}},
      {"icon", 'e', {{32512, "IDI_APPLICATION"}, {32513, "IDI_ERROR"}, {32514, "IDI_QUESTION"}, {32515, "IDI_WARNING"}, {32516, "IDI_INFORMATION"}, {32517, "IDI_WINLOGO"}, {32518, "IDI_SHIELD"}}},
      {"makeword", 'e', {}},  // WSAStartup sürümü
      {"htons", 'e', {}},     // ağ bayt sırasındaki kapı numarası
      {"inaddr", 'e', {}},    // ağ bayt sırasındaki IPv4 adresi
      {"ctxflags", 'e', {{0, "0"}}},
      {"fastfail", 'e', {{2, "FAST_FAIL_STACK_COOKIE_CHECK_FAILURE"}, {3, "FAST_FAIL_CORRUPT_LIST_ENTRY"}, {5, "FAST_FAIL_INVALID_ARG"}, {7, "FAST_FAIL_FATAL_APP_EXIT"}, {8, "FAST_FAIL_RANGE_CHECK_FAILURE"}, {10, "FAST_FAIL_GUARD_ICALL_CHECK_FAILURE"}}},
  };
  return g;
}

// API adı (A / W eki olmadan) -> "parametre sırası:grup" listesi; r: dönüş değeri
const std::unordered_map<std::string, const char*>& uses() {
  static const std::unordered_map<std::string, const char*> m = {
      {"CreateFile", "1:access 2:share 4:create 5:fattr"}, {"CreateFile2", "1:access 2:share 3:create"}, {"CreateFileMapping", "2:page"}, {"SetFileAttributes", "1:fattr"}, {"GetFileAttributes", "r:fattrret m:fattr"}, {"OpenFileMapping", "0:view"},
      {"MapViewOfFile", "1:view"}, {"MapViewOfFileEx", "1:view"}, {"MapViewOfFile2", "6:page"}, {"SetFilePointer", "3:seek"}, {"SetFilePointerEx", "3:seek"}, {"MoveFileEx", "2:move"}, {"fseek", "2:cseek"}, {"_fseeki64", "2:cseek"},
      {"VirtualAlloc", "2:alloc 3:page"}, {"VirtualAllocEx", "3:alloc 4:page"}, {"VirtualAlloc2", "4:alloc 5:page"}, {"VirtualFree", "2:free"}, {"VirtualFreeEx", "3:free"}, {"VirtualProtect", "2:page"}, {"VirtualProtectEx", "3:page"},
      {"NtAllocateVirtualMemory", "4:alloc 5:page"}, {"ZwAllocateVirtualMemory", "4:alloc 5:page"}, {"NtProtectVirtualMemory", "3:page"}, {"ZwProtectVirtualMemory", "3:page"}, {"NtFreeVirtualMemory", "3:free"},
      {"OpenProcess", "0:process"}, {"OpenThread", "0:thread"}, {"NtOpenProcess", "1:process"}, {"CreateProcess", "5:newproc"}, {"CreateProcessAsUser", "6:newproc"}, {"CreateProcessWithToken", "4:newproc"}, {"CreateProcessWithLogon", "6:newproc"},
      {"CreateThread", "4:newthread"}, {"CreateRemoteThread", "5:newthread"}, {"CreateRemoteThreadEx", "5:newthread"}, {"_beginthreadex", "4:newthread"}, {"NtQueryInformationProcess", "1:procinfo"}, {"ZwQueryInformationProcess", "1:procinfo"},
      {"NtSetInformationProcess", "1:procinfo"}, {"NtSetInformationThread", "1:threadinfo"}, {"ZwSetInformationThread", "1:threadinfo"}, {"NtQueryInformationThread", "1:threadinfo"}, {"NtQuerySystemInformation", "0:sysinfo"}, {"ZwQuerySystemInformation", "0:sysinfo"},
      {"RegOpenKeyEx", "3:key r:error"}, {"RegCreateKeyEx", "5:key r:error"}, {"RegSetValueEx", "3:regtype r:error"}, {"RegSetKeyValue", "3:regtype r:error"}, {"RegQueryValueEx", "r:error"}, {"RegQueryInfoKey", "r:error"}, {"RegOpenKey", "r:error"},
      {"RegCreateKey", "r:error"}, {"RegEnumKeyEx", "r:error"}, {"RegEnumValue", "r:error"}, {"RegDeleteValue", "r:error"}, {"RegDeleteKey", "r:error"}, {"RegDeleteKeyEx", "2:key r:error"}, {"RegGetValue", "r:error"}, {"RegCloseKey", "r:error"},
      {"WaitForSingleObject", "1:wait r:waitret"}, {"WaitForSingleObjectEx", "1:wait r:waitret"}, {"WaitForMultipleObjects", "3:wait r:waitret"}, {"WaitForMultipleObjectsEx", "3:wait r:waitret"}, {"MsgWaitForMultipleObjects", "3:wait r:waitret"},
      {"Sleep", "0:wait"}, {"SleepEx", "0:wait"}, {"SleepConditionVariableCS", "2:wait"}, {"SleepConditionVariableSRW", "2:wait"}, {"GetQueuedCompletionStatus", "4:wait"},
      {"HeapAlloc", "1:heap"}, {"HeapReAlloc", "1:heap"}, {"HeapFree", "1:heap"}, {"HeapSize", "1:heap"}, {"HeapCreate", "0:heap"}, {"RtlAllocateHeap", "1:heap"}, {"RtlFreeHeap", "1:heap"}, {"GlobalAlloc", "0:gmem"}, {"LocalAlloc", "0:lmem"},
      {"CreateToolhelp32Snapshot", "0:snap"}, {"ShowWindow", "1:show r:none"}, {"ShowWindowAsync", "1:show"}, {"WinExec", "1:show"}, {"ShellExecute", "5:show"}, {"MessageBox", "3:mbox r:mboxret"}, {"MessageBoxEx", "3:mbox r:mboxret"}, {"MessageBoxTimeout", "3:mbox r:mboxret"},
      {"socket", "0:af 1:sock 2:proto r:invsock"}, {"WSASocket", "0:af 1:sock 2:proto r:invsock"}, {"setsockopt", "1:sol 2:so"}, {"getsockopt", "1:sol 2:so"}, {"shutdown", "1:shut"}, {"inet_pton", "0:af"}, {"InetPton", "0:af"}, {"inet_ntop", "0:af"}, {"gethostbyaddr", "2:af"},
      {"WSAGetLastError", "r:wsaerr"}, {"GetLastError", "r:error"}, {"SetLastError", "0:error"}, {"GetStdHandle", "0:std"}, {"SetStdHandle", "0:std"}, {"SetWindowsHookEx", "0:hook"}, {"GetDriveType", "r:drive"},
      {"OpenSCManager", "2:scm"}, {"OpenService", "2:service"}, {"CreateService", "3:service 4:svctype 5:svcstart 6:svcerr"}, {"ChangeServiceConfig", "1:svctype 2:svcstart 3:svcerr"}, {"ControlService", "1:svcctl"},
      {"CryptAcquireContext", "3:prov 4:cryptctx"}, {"CryptCreateHash", "1:calg"}, {"CryptDeriveKey", "1:calg"}, {"CryptGenKey", "1:calg"}, {"CryptGetHashParam", "1:hashparam"}, {"CryptStringToBinary", "2:cryptstr"}, {"CryptBinaryToString", "2:cryptstr"},
      {"InternetOpen", "1:inetopen"}, {"InternetConnect", "2:port 5:inetsvc"}, {"InternetOpenUrl", "4:inetflag"}, {"HttpOpenRequest", "6:inetflag"}, {"WinHttpOpen", "1:inetopen"}, {"WinHttpConnect", "2:port"},
      {"OpenProcessToken", "1:token"}, {"OpenThreadToken", "1:token"}, {"DuplicateTokenEx", "1:token"}, {"GetTokenInformation", "1:tokenclass"}, {"SetTokenInformation", "1:tokenclass"}, {"LoadLibraryEx", "2:loadlib"}, {"GetModuleHandleEx", "0:modflag"},
      {"GetSystemMetrics", "0:metric"}, {"DefWindowProc", "1:msg"}, {"SendMessage", "1:msg"}, {"PostMessage", "1:msg"}, {"SendMessageTimeout", "1:msg"}, {"PostThreadMessage", "1:msg"}, {"DefDlgProc", "1:msg"}, {"CallWindowProc", "2:msg"}, {"SendDlgItemMessage", "2:msg"},
      {"MultiByteToWideChar", "0:cp"}, {"WideCharToMultiByte", "0:cp"}, {"SetConsoleOutputCP", "0:cp"}, {"SetConsoleCP", "0:cp"}, {"SHGetFolderPath", "1:csidl"}, {"SHGetSpecialFolderPath", "2:csidl"}, {"SHGetFolderLocation", "1:csidl"},
      {"ExitWindowsEx", "0:exitwin"}, {"CoInitializeEx", "1:coinit"}, {"CoCreateInstance", "2:clsctx"}, {"DuplicateHandle", "6:dup"}, {"SetErrorMode", "0:errmode"}, {"FormatMessage", "0:fmtmsg"},
      {"GetWindowLong", "1:gwl"}, {"SetWindowLong", "1:gwl"}, {"GetWindowLongPtr", "1:gwl"}, {"SetWindowLongPtr", "1:gwl"}, {"CreateWindowEx", "0:exstyle 3:style 4:cwpos 5:cwpos 6:cwpos 7:cwpos"}, {"SetWindowPos", "6:swp"}, {"BitBlt", "8:rop"}, {"StretchBlt", "10:rop"},
      {"CreateNamedPipe", "1:pipeopen 2:pipemode"}, {"GetAsyncKeyState", "0:vk"}, {"GetKeyState", "0:vk"}, {"RegisterHotKey", "3:vk"}, {"keybd_event", "0:vk"}, {"IsProcessorFeaturePresent", "0:feature"}, {"CertOpenStore", "1:certenc"},
      {"__fastfail", "0:fastfail"}, {"mouse_event", "0:mouseevent"}, {"RaiseException", "0:exception"}, {"DrawText", "4:dt"}, {"WSAStartup", "0:makeword"},
      {"connect", "r:sockerr"}, {"bind", "r:sockerr"}, {"listen", "r:sockerr"}, {"send", "r:sockerr"}, {"recv", "r:sockerr"}, {"sendto", "r:sockerr"}, {"recvfrom", "r:sockerr"}, {"select", "r:sockerr"}, {"ioctlsocket", "r:sockerr"},
      {"accept", "r:invsock"}, {"LoadCursor", "1:cursor"}, {"LoadIcon", "1:icon"},
      // Yapı alanları
      {"STARTUPINFO.dwFlags", "0:startf"}, {"STARTUPINFO.wShowWindow", "0:show"}, {"SHELLEXECUTEINFO.fMask", "0:seemask"}, {"SHELLEXECUTEINFO.nShow", "0:show"}, {"WNDCLASS.style", "0:clsstyle"}, {"WNDCLASSEX.style", "0:clsstyle"},
      {"LUID_AND_ATTRIBUTES.Attributes", "0:priv"}, {"MEMORY_BASIC_INFORMATION.State", "0:memstate"}, {"MEMORY_BASIC_INFORMATION.Type", "0:memtype"}, {"MEMORY_BASIC_INFORMATION.Protect", "0:page"},
      {"MEMORY_BASIC_INFORMATION.AllocationProtect", "0:page"}, {"SERVICE_STATUS.dwServiceType", "0:svctype"}, {"SERVICE_STATUS.dwCurrentState", "0:svcstate"}, {"SERVICE_STATUS.dwControlsAccepted", "0:svcaccept"},
      {"SERVICE_STATUS.dwWin32ExitCode", "0:error"}, {"SERVICE_STATUS_PROCESS.dwCurrentState", "0:svcstate"}, {"INPUT.type", "0:input"}, {"KEYBDINPUT.dwFlags", "0:keyevent"}, {"KEYBDINPUT.wVk", "0:vk"}, {"MOUSEINPUT.dwFlags", "0:mouseevent"},
      {"KBDLLHOOKSTRUCT.vkCode", "0:vk"}, {"CONTEXT.ContextFlags", "0:context"}, {"EXCEPTION_RECORD.ExceptionCode", "0:exception"}, {"WIN32_FIND_DATA.dwFileAttributes", "0:fattr"}, {"MSG.message", "0:msg"}, {"CWPSTRUCT.message", "0:msg"},
      {"SOCKADDR.sa_family", "0:af"}, {"sockaddr.sa_family", "0:af"}, {"SOCKADDR_IN.sin_family", "0:af"}, {"SOCKADDR_IN.sin_port", "0:htons"}, {"IN_ADDR.S_un.S_addr", "0:inaddr"}, {"SOCKADDR_IN6.sin6_family", "0:af"}, {"SOCKADDR_IN6.sin6_port", "0:htons"},
      {"IMAGE_DOS_HEADER.e_magic", "0:dosmagic"}, {"IMAGE_NT_HEADERS32.Signature", "0:ntmagic"}, {"IMAGE_NT_HEADERS64.Signature", "0:ntmagic"}, {"IMAGE_OPTIONAL_HEADER32.Magic", "0:optmagic"}, {"IMAGE_OPTIONAL_HEADER64.Magic", "0:optmagic"},
      {"IMAGE_FILE_HEADER.Machine", "0:machine"}, {"IMAGE_SECTION_HEADER.Characteristics", "0:scn"},
      {"addrinfo.ai_family", "0:af"}, {"addrinfo.ai_socktype", "0:sock"}, {"addrinfo.ai_protocol", "0:proto"}, {"ADDRINFO.ai_family", "0:af"}, {"ADDRINFO.ai_socktype", "0:sock"}, {"ADDRINFO.ai_protocol", "0:proto"},
  };
  return m;
}

const Group* groupOf(const std::string& api, int param) {
  auto it = uses().find(api);
  if (const size_t dot = api.find('.'); dot != api.npos && it == uses().end() && dot > 1 && (api[dot - 1] == 'A' || api[dot - 1] == 'W')) it = uses().find(api.substr(0, dot - 1) + api.substr(dot));
  if (it == uses().end() && api.size() > 2 && (api.back() == 'A' || api.back() == 'W') && islower((unsigned char)api[api.size() - 2])) it = uses().find(api.substr(0, api.size() - 1));
  if (it == uses().end() && api.size() > 2 && (api.back() == 'A' || api.back() == 'W')) it = uses().find(api.substr(0, api.size() - 1));
  if (it == uses().end()) return nullptr;
  const std::string key = param == -2 ? "m:" : param < 0 ? "r:" : std::format("{}:", param);  // -2: dönüş değerine uygulanan maske
  for (const char* p = it->second; *p;) {
    const char* e = strchr(p, ' ');
    const std::string w = e ? std::string(p, e) : std::string(p);
    if (w.rfind(key, 0) == 0)
      for (const Group& g : groups())
        if (w.substr(key.size()) == g.id) return &g;
    if (!e) break;
    p = e + 1;
  }
  return nullptr;
}
}  // namespace

// Kullanıcının enum'u: adıyla ya da "YAPI.alan" biçiminde
static const UserTypes::Values* userEnum(const std::string& api, int param) {
  const UserTypes* u = scopeTypes();
  const DebugInfo* d = scopeDebug();
  if (!u && !d) return nullptr;
  if (param == kEnumParam) return findEnum(api);
  const size_t dot = api.find('.');
  if (param || dot == api.npos) return nullptr;
  const ApiStruct* s = u ? u->structure(api.substr(0, dot)) : nullptr;
  if (!s && d) s = d->structure(api.substr(0, dot));
  if (!s) return nullptr;
  for (auto& f : s->f)
    if (f.name.size() == api.size() - dot - 1 && api.compare(dot + 1, api.npos, f.name) == 0) return findEnum(f.type);
  return nullptr;
}
static char enumKind(const UserTypes::Values& v) {  // en az üç ayrı bit ve başka bir şey yoksa bayraktır
  u64 bits = 0;
  for (auto& [n, x] : v)
    if (x && !(x & (x - 1))) bits |= x;
  for (auto& [n, x] : v)
    if (x & ~bits) return 'e';
  return std::popcount(bits) >= 3 ? 'f' : 'e';
}

char constantKind(const std::string& api, int param) {
  if (const auto* v = userEnum(api, param)) return enumKind(*v);
  const Group* g = groupOf(api, param);
  return g ? g->kind : 0;
}
std::string constantName(const std::string& api, int param, u64 v) {
  if (const auto* e = userEnum(api, param)) {
    for (auto& [n, x] : *e)
      if (x == v) return n;
    if (enumKind(*e) != 'f' || !v) return "";
    std::string s;
    u64 left = v;
    for (auto& [n, x] : *e)
      if (x && (left & x) == x) s += (s.empty() ? "" : " | ") + n, left &= ~x;
    if (!s.empty() && left) s += std::format(" | 0x{:X}", left);
    return s;
  }
  const Group* g = groupOf(api, param);
  if (!g) return "";
  v = (u32)v;
  if (!strcmp(g->id, "makeword")) return std::format("MAKEWORD({}, {})", v & 255, v >> 8 & 255);
  if (!strcmp(g->id, "htons")) return v && v <= 0xFFFF ? std::format("htons({})", (v >> 8 | v << 8) & 0xFFFF) : "";
  if (!strcmp(g->id, "inaddr")) return !v ? "INADDR_ANY" : v == 0xFFFFFFFF ? "INADDR_NONE" : std::format("inet_addr(\"{}.{}.{}.{}\")", v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24);
  if (!strcmp(g->id, "vk") && ((v >= '0' && v <= '9') || (v >= 'A' && v <= 'Z'))) return std::format("'{}'", (char)v);
  for (const Value& x : g->v)
    if (x.v == v && (v || g->kind != 'f')) return x.name;
  if (g->kind == 'e' || !v) return "";
  std::string s;
  u64 left = v;
  if (g->kind == 'm')
    for (const Value& x : g->v)
      if (x.v < 16 && x.v == (v & 15) && x.v) s = x.name, left &= ~15ull;
  for (const Value& x : g->v) {
    if (g->kind == 'm' && x.v < 16) continue;
    if (x.v && (left & x.v) == x.v) s += (s.empty() ? "" : " | ") + std::string(x.name), left &= ~x.v;
  }
  if (s.empty()) return "";
  if (left) s += std::format(" | 0x{:X}", left);
  return s;
}

std::string resultName(u32 v) {
  static const std::unordered_map<u64, std::string> names = [] {
    std::unordered_map<u64, std::string> m;
    for (const Group& g : groups())
      if (!strcmp(g.id, "result") || !strcmp(g.id, "error"))
        for (const Value& x : g.v) {
          if (g.id[0] == 'r') m[x.v] = x.name;
          else if (x.v && x.v <= 0xFFFF) m.emplace(0x80070000 | x.v, std::format("HRESULT_FROM_WIN32({})", x.name));
        }
    return m;
  }();
  const auto it = names.find(v);
  return it == names.end() ? "" : it->second;
}

std::vector<std::string> constantsOf(u64 value) {
  std::vector<std::string> r;
  if (const UserTypes* u = scopeTypes())
    for (auto& d : u->list())
      if (d.kind == TypeDef::Enum)
        if (const auto* v = u->enumeration(d.name))
          for (auto& [n, x] : *v)
            if (x == value) r.push_back(n);
  for (const Group& g : groups())
    for (const Value& x : g.v)
      if (x.v == value && (value || g.kind != 'f') && std::find(r.begin(), r.end(), x.name) == r.end()) r.push_back(x.name);
  return r;
}

std::string numberText(u64 v, int size, const std::string& form) {
  if (form.empty()) return "";
  if (form[0] == '=') return form.substr(1);
  if (size < 1 || size > 8) size = 8;
  const u64 m = maskOf(size), u = v & m;
  const i64 s = signExt(u, size);
  switch (form[0]) {
    case 'h': return std::format("0x{:X}", u);
    case 'd': return s == INT64_MIN ? "" : std::to_string(s);
    case 'u': return std::to_string(u);
    case 'o': return u ? std::format("0{:o}", u) : "0";
    case 'n': return std::format("~0x{:X}", ~u & m);
    case 'b': {
      std::string b;
      const int w = u ? 64 - std::countl_zero(u) : 1, n = std::max((w + 3) / 4 * 4, 4);
      for (int i = n - 1; i >= 0; i--) b += (u >> i & 1) ? '1' : '0', b += i && i % 4 == 0 ? "'" : "";
      return "0b" + b;
    }
    case 'c': {
      std::string t;
      for (int i = size - 1; i >= 0; i--) {
        const u8 c = (u8)(u >> (i * 8));
        if (!c && t.empty()) continue;
        if (c == '\n') t += "\\n";
        else if (c == '\t') t += "\\t";
        else if (c == '\r') t += "\\r";
        else if (c < 0x20 || c > 0x7E) return "";
        else if (c == '\'' || c == '\\') t += '\\', t += (char)c;
        else t += (char)c;
      }
      return t.empty() ? "" : "'" + t + "'";
    }
    default: return "";
  }
}

}  // namespace nester
