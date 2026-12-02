Command to compile: g++ -std=c++17 -O2 -Wall -Wextra source/main.cpp -o gateway -lpthread
Command to test: python3 public/test_gateway.py --gateway-cmd './gateway {listen} {authorizer}'

Dependencies: Boost.Asio, <iostream>, <thread>, <vector>, <string>.

Path to the resulting exectuble: /workspace/Week10/main/gateway

How to invoke the program with the two IP port arguments: ./server <listen IP:port> <authorizer IP:port>


Questions:
1. Why can one recv() return only part of an ISO 8583 message?
Answer: Because TCP provides an unstructured stream of bytes, the network can split the data across multiple packets and thats how we could get only a part of the iso 8583 message.

2. What is the difference between the listening socket and an accepted socket?
Answer: The listening socket (or acceptor) listens for incoming TCP connection requests and completes the TCP handshake but does not send or receive ISO 8583 messages.
The accepted socket (or client) represents one connection to a specific client or server, all read message and send message calls happen inside of this socket.

3. Why does a successful send() not always mean that all requested bytes were sent?
Answer: Because send() can accept fewer bytes if there is an issue with the connection, TCP flow control or you are dealing with a slow peer.

4. How can the gateway serve several long-lived client connections concurrently?
Answer: with a worker pool and using asynchronous operation (async_read/async/write) that ensure each client has a thread and does not interfere with others.

5. When one authorizer connection fails, what should happen to the other active clients?
Answer: It should terminate only that clients process, but it should not interfere with the others as they are in other threads.