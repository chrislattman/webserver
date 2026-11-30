import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketException;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
// import java.util.concurrent.Semaphore;
import java.util.concurrent.locks.ReentrantLock;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

/**
 * Server class which contains the main server loop and client thread.
 */
public class Server {
    enum Nettype {
        IPv4,
        IPv6
    }

    private static final int PORT_NUMBER = 8080;
    private static ReentrantLock mutex;
    // private static Semaphore binarySemaphore;
    private static long counter = 0;

    /**
     * Handles client connections.
     */
    private static class ClientHandler extends Thread {
        private Socket clientSocket;
        private PrintWriter out;
        private SimpleDateFormat currentTime;
        private StringBuilder content;

        /**
         * Constructor for client connection thread.
         *
         * @param socket socket of client
         */
        public ClientHandler(Socket socket) {
            this.clientSocket = socket;
        }

        /**
         * Called by the start() function asynchronously.
         */
        public void run() {
            // try-with-resources closes the socket even after an error
            try (Socket socket = this.clientSocket) {
                // Reading the request happens here rather than in main() so
                // that a slow or silent client only holds up its own thread,
                // not the accept loop. The timeout bounds how long an idle
                // client can tie it up.
                socket.setSoTimeout(10000);
                // use clientMessageBytes = in.readNBytes(4096); to wait for all bytes
                // Reading into a fixed-size buffer (rather than
                // BufferedReader.readLine()) caps how much a client can make
                // us buffer while looking for the end of the line
                byte[] clientMessageBytes = new byte[4096];
                InputStream in = socket.getInputStream();
                int n = in.read(clientMessageBytes);
                if (n <= 0) {
                    return; // client closed the connection without sending anything
                }
                String clientMessage = new String(clientMessageBytes, 0, n, StandardCharsets.UTF_8);
                String requestLine = clientMessage.split("\r\n", 2)[0]; // this keeps the rest of the body in one String
                // Only accepting HTTP GET requests
                if (!requestLine.startsWith("GET")) {
                    socket.shutdownOutput();
                    return;
                }
                System.out.println(requestLine);

                // critical section
                mutex.lock(); // using a mutex
                // binarySemaphore.acquireUninterruptibly(); // using a binary semaphore
                ++counter;
                System.out.println("Handling request #" + counter);
                // binarySemaphore.release();
                mutex.unlock();

                // use out = new DataOutputStream(this.clientSocket.getOutputStream());
                // to write a byte array to a socket
                out = new PrintWriter(this.clientSocket.getOutputStream(), true);

                // print with explicit "\r\n" rather than println: println
                // appends the platform line separator, which is "\r\n" on
                // Windows and would make every line end in "\r\r\n"
                out.print("HTTP/1.1 200 OK\r\n");

                // Locale.US so day/month names are always English, and dd so
                // the day always has 2 digits, as HTTP dates require
                currentTime = new SimpleDateFormat("'Date: 'EEE, dd MMM yyyy HH:mm:ss 'GMT'", Locale.US);
                currentTime.setTimeZone(TimeZone.getTimeZone("GMT"));
                out.print(currentTime.format(new Date()) + "\r\n");

                out.print("Server: Web Server\r\n");
                out.print("Last-Modified: Thu, 04 Apr 2024 16:45:18 GMT\r\n");
                out.print("Accept-Ranges: bytes\r\n");

                content = new StringBuilder();
                content.append("What's up? This server was written in Java. Your IP address is ");
                content.append(this.clientSocket.getInetAddress().getHostAddress());
                content.append("\r\n");

                out.print("Content-Length: " + content.length() + "\r\n");
                out.print("Content-Type: text/html\r\n");
                out.print("\r\n");
                out.print(content.toString());

                out.close(); // same effect as clientSocket.shutdownOutput()
            } catch (IOException e) {
                // Only affects this connection
                System.err.println("ClientHandler: " + e);
            }
        }
    }

    /**
     * Main server loop for the web server.
     *
     * @param args unused
     */
    public static void main(String[] args) {
        Nettype netType = Nettype.IPv4;
        switch (netType) {
            case IPv4:
                System.out.println("Using IPv4");
                break;
            case IPv6:
                System.out.println("Using IPv6");
                break;
            default:
                System.out.println("Unknown protocol.");
                break;
        }

        String[] cmd = {"date"};
        try {
            Process process = Runtime.getRuntime().exec(cmd);
            BufferedReader output = new BufferedReader(new InputStreamReader(process.getInputStream()));
            System.out.println("Current time: " + output.readLine());
            output.close();
            process.waitFor();
        } catch (IOException | InterruptedException e) {
            e.printStackTrace();
        }

        try {
            InetAddress[] ipaddrs = InetAddress.getAllByName("www.google.com");
            System.out.println("IPv4 addresses associated with www.google.com:");
            for (InetAddress res : ipaddrs) {
                if (res instanceof Inet4Address) {
                    System.out.println(res.getHostAddress());
                }
            }
        } catch (UnknownHostException e) {
            e.printStackTrace();
        }

        // Use the argument only if it's a whole number in [10000, 65535];
        // anything else (including values that used to wrap around via
        // & 65535, or non-numbers) falls back to the default port
        int portNumber = PORT_NUMBER;
        if (args.length == 1) {
            try {
                int parsed = Integer.parseInt(args[0]);
                if (parsed >= 10000 && parsed <= 65535) {
                    portNumber = parsed;
                }
            } catch (NumberFormatException e) {
                // keep the default port
            }
        }

        mutex = new ReentrantLock();
        // binarySemaphore = new Semaphore(1);

        ServerSocket serverSocket = null;
        try {
            // SO_REUSEADDR only has an effect if it's set before binding, so
            // create the socket unbound, set it, then bind
            serverSocket = new ServerSocket();
            serverSocket.setReuseAddress(true);
            serverSocket.bind(new InetSocketAddress(InetAddress.getLoopbackAddress(), portNumber),
                Integer.MAX_VALUE); // InetAddress.getByName("127.0.0.1") or InetAddress.getByName("::1") for IPv6
            Socket clientSocket;
            while (true) {
                // To connect to a server:
                // Socket sock = new Socket("127.0.0.1", 5000);
                try {
                    clientSocket = serverSocket.accept();
                } catch (SocketException e) {
                    if (serverSocket.isClosed()) {
                        throw e;
                    }
                    // e.g. too many open files: only affects one connection
                    System.err.println("accept: " + e);
                    continue;
                }
                // Joining threads in batches would make the accept loop wait
                // on the slowest client in the batch, so let each thread
                // finish on its own
                new ClientHandler(clientSocket).start();
            }
        } catch (IOException e) {
            e.printStackTrace();
            try {
                if (serverSocket != null) {
                    serverSocket.close();
                }
            } catch (IOException exc) {
                exc.printStackTrace();
            }
        }
    }
}
