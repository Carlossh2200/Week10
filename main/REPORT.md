ss -tan responds with:
State            Recv-Q           Send-Q                     Local Address:Port                      Peer Address:Port            Process           
LISTEN           0                511                            127.0.0.1:39187                          0.0.0.0:*                                 
LISTEN           0                5                              127.0.0.1:8583                           0.0.0.0:*                                 
LISTEN           0                4096                           127.0.0.1:8584                           0.0.0.0:*                   

Which means that the network is not acknowledging the data.

No response arrives within 30 seconds: 120574 22:03:17.354257 poll([{fd=13, events=POLLIN}], 1, 29999) = 0 (Timeout)

This tells us that the problem is how the gateway handles upstream response

suspicios file and function: gateway/src/session.cpp:237:std::string prepare_upstream_frame(const std::string& message) { <-- used  grep -RInE 'upstream' gateway/

std::string prepare_upstream_frame(const std::string& message) {
    const std::string_view body(message.data()+2,message.size()-2);
    return encode_frame(body,message.size()); <-- change to body.size()

    