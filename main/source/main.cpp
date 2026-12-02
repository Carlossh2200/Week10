#include <boost/asio.hpp> 
#include <iostream>
#include <thread>
#include <vector>
#include <string>

using namespace std;
using namespace boost::asio;
using tcp = ip::tcp;

// Read a message from a socket
vector<unsigned char> read_message(tcp::socket& socket)
{
    unsigned char header[2];

    read(socket, buffer(header, 2));

    int length = header[0] * 256 + header[1];

    vector<unsigned char> message(length);

    if (length > 0)
    {
        read(socket, buffer(message));
    }

    return message;
}

// Send a message through a socket
void send_message(tcp::socket& socket, vector<unsigned char> message)
{
    int length = message.size();

    unsigned char header[2];

    header[0] = length / 256;
    header[1] = length % 256;

    write(socket, buffer(header, 2));

    if (length > 0)
    {
        write(socket, buffer(message));
    }
}

//Step 3: Connect to the authorizer
// Handle each connected client
void handle_client(tcp::socket client, string auth_ip, string auth_port)
{
    try
    {
        io_context io;

        // Connect to the authorizer
        tcp::resolver resolver(io);
        //client = communication between the client and the server
        //auth_socket = communication between the server and the authorizer
        tcp::socket auth_socket(io);

        auto endpoints = resolver.resolve(auth_ip, auth_port);
        connect(auth_socket, endpoints);

        //Main communication loop
        // Keep communicating until the client disconnects
        while (true)
        {
            //1. Client sends a message
            //2. Server reads the message
            //3. Server forwards it to the authorizer
            //4. Authorizer processes it and sends a response
            //5. Server reads the response
            //6. Server forwards the response to the client
            //7. Repeat.
            vector<unsigned char> request = read_message(client);

            send_message(auth_socket, request);

            vector<unsigned char> response = read_message(auth_socket);

            send_message(client, response);
        }
    }
    catch (exception& e)
    {
        cout << "Client disconnected or error: " << e.what() << endl;
    }
}

int main(int argc, char* argv[])
{
    if (argc != 3)
    {
        cout << "Usage: server <listen IP:port> <authorizer IP:port>" << endl;
        return 1;
    }

    try
    {
        // Get the server IP and port
        string listen_address = argv[1];
        string auth_address = argv[2];

        // Separate IP and port
        int position = listen_address.find(':');
        string listen_ip = listen_address.substr(0, position);
        string listen_port = listen_address.substr(position + 1);

        position = auth_address.find(':');
        string auth_ip = auth_address.substr(0, position);
        string auth_port = auth_address.substr(position + 1);

        io_context io;

        // Create the server
        tcp::resolver resolver(io);
        auto endpoints = resolver.resolve(listen_ip, listen_port);

        tcp::acceptor acceptor(io, *endpoints.begin());

        cout << "Server is running..." << endl;

        while (true)
        {
            //Step 1: The main thread is waiting for clients
            // Wait for a client to connect
            tcp::socket client(io);
            
            //acceptor is responsible for listening for incoming connections.
            acceptor.accept(client);

            cout << "New client connected!" << endl;

            //Step 2: Create a new thread
            //This is where the multithreading happens
            // Create a new thread for this client
            //That new thread runs handle_client()
            //The main thread immediately goes back to waiting for another client
            thread client_thread(handle_client,move(client),auth_ip,auth_port);

            client_thread.detach();
        }
    }
    catch (exception& e)
    {
        cout << "Server error: " << e.what() << endl;
    }

    return 0;
}
