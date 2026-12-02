# Build 4.9.17 — endpoint robustness on real hardware
- Interval field for LS/FS interrupt endpoints fixed (3..10); bInterval=1 gave an invalid value.
- Halted endpoints (error completion) are recovered (Reset Endpoint + Set TR Dequeue Pointer) for EP0 and
  interrupt endpoints.
- Tests: tests/m059 (interval table, recovery), tests/m062 (EP0 stall recovery).
