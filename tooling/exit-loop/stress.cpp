// TEMPORARY: service() of the Windows mDNS code, reduced to who owns the alarm.
#include "src/thread_safe.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <thread>
#ifdef FIXED
using context_t = safe::alarm_t<void *>;
#else
using context_t = safe::alarm_t<void *>::element_type;
#endif
std::atomic<context_t *> slot;
LONG CALLBACK crashed(PEXCEPTION_POINTERS e) {
  if (e->ExceptionRecord->ExceptionCode != 0xC0000005) return EXCEPTION_CONTINUE_SEARCH;
  void *at = e->ExceptionRecord->ExceptionAddress; HMODULE nt = GetModuleHandleA("ntdll");
  printf("0xC0000005 at %p (ntdll+0x%llx), address %llx, in the %s thread\n", at, (unsigned long long) ((char *) at - (char *) nt), (unsigned long long) e->ExceptionRecord->ExceptionInformation[1], slot.load() ? "?" : "callback or waiting");
  for (auto name : {"RtlReleaseSRWLockExclusive", "RtlAcquireSRWLockExclusive", "RtlWakeConditionVariable", "RtlWakeAllConditionVariable"}) printf("  %s = ntdll+0x%llx\n", name, (unsigned long long) ((char *) GetProcAddress(nt, name) - (char *) nt));
  fflush(stdout); TerminateProcess(GetCurrentProcess(), 0xC0000005); return 0;
}
int main() {
  AddVectoredExceptionHandler(1, crashed);
  std::jthread callback {[](std::stop_token stop) {
    while (!stop.stop_requested()) if (auto *context = slot.exchange(nullptr)) {
#ifdef FIXED
      std::unique_ptr<context_t> alarm {context}; (*alarm)->ring((void *) 1);
#else
      context->ring((void *) 1);
#endif
    }
  }};
  for (int i = 0; i < 3000000; ++i) {
    auto alarm = safe::make_alarm<void *>();
#ifdef FIXED
    slot = new context_t {alarm};
#else
    slot = alarm.get();
#endif
    alarm->wait();
  }
  puts("3000000 rounds, no crash");
}
