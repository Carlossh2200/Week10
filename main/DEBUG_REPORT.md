Bug: AssertionError: SQLite mismatch:
expected=[('005001', 'DECLINED', '61'), ('005002', 'DECLINED', '14'), ('005003', 'DECLINED', '03')]
actual=[('005001', 'PENDING', None), ('005002', 'PENDING', None), ('005003', 'PENDING', None)]

 break record_transaction
Breakpoint 1 at 0x60df3ff90feb: file /workspace/Week10/main/gateway/src/session.cpp, line 56.

Thread 2 "gateway" hit Breakpoint 1, payment_gateway::Session::record_transaction (this=0x755da4000cd0, msg=..., direction=0x5bd3bb6a2ac8 "request")
    at /workspace/Week10/main/gateway/src/session.cpp:56


56          if(!database_)return;
(gdb) info args
this = 0x755da4000cd0
msg = @0x755da8dfcd80: {mti = "0100", present = {_M_elems = {false, false, true, false, true, false, false, false, false, false, false, true, false, true, 
      false <repeats 23 times>, true, false, false, false, false, true, false <repeats 86 times>}}, fields = {_M_elems = {"", "", "4", '1' <repeats 15 times>, 
      "", "000001000000", "", "", "", "", "", "", "005001", "", "1208", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", 
      "", "", "000000005001", "", "", "", "", "MERCHANT0000001", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", 
      "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", 
      "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", ""}}}
direction = 0x5bd3bb6a2ac8 "request"
(gdb) finish
Run till exit from #0  payment_gateway::Session::record_transaction (this=0x755da4000cd0, msg=..., direction=0x5bd3bb6a2ac8 "request")
    at /workspace/Week10/main/gateway/src/session.cpp:56
payment_gateway::Session::start (this=0x755da4000cd0) at /workspace/Week10/main/gateway/src/session.cpp:303
303                         record_transaction(response,"request");
(gdb) step

Thread 2 "gateway" hit Breakpoint 1, payment_gateway::Session::record_transaction (this=0x755da4000cd0, msg=..., direction=0x5bd3bb6a2ac8 "request")
    at /workspace/Week10/main/gateway/src/session.cpp:56
56          if(!database_)return;
(gdb) info args
this = 0x755da4000cd0
msg = @0x755da8dfde50: {mti = "0110", present = {_M_elems = {false <repeats 11 times>, true, false, true, false <repeats 23 times>, true, false, true, 
      false <repeats 89 times>}}, fields = {_M_elems = {"", "", "", "", "", "", "", "", "", "", "", "005001", "", "1208", "", "", "", "", "", "", "", "", "", 
      "", "", "", "", "", "", "", "", "", "", "", "", "", "", "000000005001", "", "61", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", 
      "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", 
      "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", ""}}}
direction = 0x5bd3bb6a2ac8 "request"
(gdb) shell grep -rn  "record_transaction" gateway/src/
gateway/src/session.cpp:55:void Session::record_transaction(const ParsedMessage& msg, const char* direction) {
gateway/src/session.cpp:138:            try { record_transaction(message,direction); }
gateway/src/session.cpp:302:                    record_transaction(request,"request");
gateway/src/session.cpp:303:                    record_transaction(response,"request"); <-- this is the bug, "request" hardcoded instead of "response"
gateway/src/session.cpp:318:            try { record_transaction(request,"request"); }
gateway/src/session.cpp:340:                record_transaction(response,"response");

