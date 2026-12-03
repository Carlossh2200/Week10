DAY 2:
Command to compile: g++ -std=c++17 -O2 -Wall -Wextra source/main.cpp -o gateway -lpthread Command to test: python3 public/test_gateway.py --gateway-cmd './gateway {listen} {authorizer}'

Dependencies: Boost.Asio, , , , .

Path to the resulting exectuble: /workspace/Week10/main/gateway

How to invoke the program with the two IP port arguments: ./server

Questions:

Why can one recv() return only part of an ISO 8583 message? Answer: Because TCP provides an unstructured stream of bytes, the network can split the data across multiple packets and thats how we could get only a part of the iso 8583 message.

What is the difference between the listening socket and an accepted socket? Answer: The listening socket (or acceptor) listens for incoming TCP connection requests and completes the TCP handshake but does not send or receive ISO 8583 messages. The accepted socket (or client) represents one connection to a specific client or server, all read message and send message calls happen inside of this socket.

Why does a successful send() not always mean that all requested bytes were sent? Answer: Because send() can accept fewer bytes if there is an issue with the connection, TCP flow control or you are dealing with a slow peer.

How can the gateway serve several long-lived client connections concurrently? Answer: with a worker pool and using asynchronous operation (async_read/async/write) that ensure each client has a thread and does not interfere with others.

When one authorizer connection fails, what should happen to the other active clients? Answer: It should terminate only that clients process, but it should not interfere with the others as they are in other threads.


DAY 3:

Secure coding questions:

1. A FIXED field contains only five bytes, but its specification requires six.
Why is it unsafe to call substr(offset, 6) without first checking the
remaining length? Describe a safe bounds check.
Answer: because substr doesn't throw an exception when count exceeds the remaining characters in the string,
it keeps grabbing characters of the wire and can cause a truncated message that we are not aware of.
a safe bounds check would check offset <= wire.size().

2. Why can if (offset + length > wire.size()) be an unsafe bounds check when
offset and length use std::size_t? Write an equivalent check that
avoids integer overflow.
Answer: Because if the size of size_t is overflowed it will show a small number even though that is not
the case. A check that avoids integer overflow is a substraction like length > wire.size() - offset.

3. A function copies 24 incoming bytes into char buffer[16]. Explain the
memory-safety violation and how memory corruption might, under some
conditions, lead to arbitrary code execution. Name one coding-level defense.
Answer: it writes 8 bytes past the end of buffer[], writing past that can overwrite important data
for the code to function. A safe defense would be to use safer methods like std::string or std::array with
length validation before copying.

4. A parser allocates std::vector<char> buffer(32) and then calls
std::memcpy(buffer.data(), input, declared_length), where
declared_length comes from the incoming message. Identify the buffer
overflow risk and explain which checks must happen before the copy.
Answer: It will create a heap overflow if its more than 32, corrupting objects.
We can check that declared_length <= buffer.size() and remaining_input_bytes >= declared_length.

5. A developer writes std::printf(received_text) to log an ISO 8583 field.
Explain how an attacker could abuse this format-string injection mistake.
Why is std::printf("%s", received_text) safer, and what additional
precautions are needed when logging untrusted strings?
Answer: Because when not specified, the printf function will treat variuos letters as directives, like
%n will write the number of bytes printed so far into an address, putting %s explicitly will only print
the characters rather than pass them as directives.