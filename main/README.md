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

Day 4: SQL and relational database questions.
1. What is SQL injection? Explain the difference between the SQL statement and its bound parameter values, and why parameterized queries protect against this vulnerability.
Answer: SQL injection is when someone tries to pass you a query instead of a field for malicious intent.
The SQL statement is the function or action that is going to happen at the database and the bound parameter values
are placeholder for the actual data values, they pass as a string so even if you pass a SQL command it will treat
it as a string and no harm will be done.

2. Explain the purpose of a primary key and a foreign key in a relational database. Give an example of how each could be used in a transaction-processing system.
Answer: A primary key uniquely identifies a row in a database, a foreign key links a row in one table to a row in another table, they
reference the primary key of another table to link rows together and enforce referencial integrity.

3. A transaction requires two related database updates, but the second one fails. Explain atomicity and how COMMIT and ROLLBACK preserve a consistent result.
Answer: Atomicity means an operation has to fully complete, it doesn't allow partial completions, Commit and Rollback preserve a consistent result because with commit the full operation gets checked and if something failed along the way then rollback dicards the changes.

4. Two database clients read the same record and both attempt to update it. What is a lost update? Explain one database-level method of preventing it.
Answer: A lost update is when two transactions in the database happen at the same or almost the same time and the last one overwrites the previous one. We can prevent it with atomic write operations, taking control of the writing privileges for a short amount of time.

5. A database contains millions of transaction records. Explain how an index can speed up searches by a transaction reference and date, and identify one cost of maintaining indexes.
Answer: Indexes speed up database searches because they save queries so that process of going and finding the data is already done, one of the most common cost of maintaining indexes is that they consume a lot of space, requiring regular maintenace.

Build instructions:
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 tests/public/test_persistence.py --gateway ./build/gateway
ISO8583_DB_PATH=/tmp/day04.sqlite ./build/gateway 127.0.0.1:8500 127.0.0.1:8501

Initialize an empty database:
python3 tools/init_database.py --db /tmp/day04.sqlite --reset


DAY 5 QUESTIONS:

1. Why can a gateway reject a request locally while an upstream authorization remains necessary for allowed requests?
Answer: Because the gateway has a set of rules that take into account some pre-authorization rules, like amount limits in DE4, PAN format, Luhn check or local merchan registration; But upstream authorization add checks that involve issuer and the account state, the cardholder funds/limits, the PIN verification and scheme level risk rules required to grant an approval or issuer decision. 

2. Explain how backpressure differs from a transaction policy check.
Answer: Backpressure is a transport and flow control mechanism that regulates how fast data is read and written across sockets/workers when the downstream or I/O cannot keep up, prevents dropped connections under load or uncontrolled memory growth.
Transaction policy checks are business and protocol rules evaluated on parsed financial messages to decide wether a transaction is eligible to forward or should be rejected with an specific DE39 code.

3. Why should policy evaluation return an explicit result and reason instead of mixing database writes into every rule?
Answer: Because if er write the ACCEPT or DECLINED reason in every check, records might mix up in the future if a policy is changed or a rule is reordered, and records are more prone to be duplicated; In we return an explicit result and reason using our validation we make sure only one write into the database is made.


4. What is the risk of treating an SQL lookup failure as “merchant not registered”?
Answer: Because we cannot mix technical failures as business rules failures, operators will be mislead into thinking database fault from businees rules failures.

5. Why is a monotonic clock preferable to wall-clock time when measuring gateway latency?
Answer: Because a monotonic clock only moves forward and is immune to clock adjustments or manual time changes.


Branch:
Week10Day5Assignment