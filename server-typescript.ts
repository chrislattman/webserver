/**
 * To compile this TypeScript file into JavaScript, run
 * $ npm i -D typescript @types/node
 * $ npx tsc --strict server-typescript.ts
 */
import { Buffer } from "node:buffer";
import { spawnSync } from "node:child_process";
import { lookup } from "node:dns";
import { Server, Socket, createServer } from "node:net";

const INT_MAX = 2147483647;
const PORT_NUMBER = 8080;
var counter = 0;

enum Nettype {
    IPv4,
    IPv6,
}

/**
 * Prints out error if it isn't undefined.
 *
 * @param err possible error
 */
function checkError(err: Error | undefined) {
    if (err !== undefined) {
        console.error(err);
    }
}

/**
 * Signal handler for Ctrl + C (SIGINT).
 *
 * @param server server to close
 */
function signalHandler(server: Server) {
    process.on("SIGINT", () => {
        server.close(checkError);
        process.exit(0);
    });
}

/**
 * Sends the HTTP response to a client.
 *
 * @param socket client socket
 */
function sendResponse(socket: Socket) {
    // "critical section"
    ++counter;
    console.log("Handling request #" + counter);

    let serverMessage = "HTTP/1.1 200 OK\r\n";

    let now = new Date();
    serverMessage += `Date: ${now.toUTCString()}\r\n`;

    serverMessage += "Server: Web Server\r\n";
    serverMessage += "Last-Modified: Thu, 04 Apr 2024 16:45:18 GMT\r\n";
    serverMessage += "Accept-Ranges: bytes\r\n"

    let content = `What's up? This server was written in TypeScript (Node.js). Your IP address is ${socket.remoteAddress}\r\n`;

    serverMessage += `Content-Length: ${content.length}\r\n`;
    serverMessage += "Content-Type: text/html\r\n\r\n";
    serverMessage += content;
    socket.end(serverMessage);
}

/**
 * Main server loop for the web server.
 */
function main() {
    const netType = Nettype.IPv4;
    switch (netType) {
        case Nettype.IPv4:
            console.log("Using IPv4");
            break;
        // case Nettype.IPv6:
        //     console.log("Using IPv6");
        //     break;
        default:
            console.log("Unknown protocol.");
            break;
    }

    let date = spawnSync("date");
    process.stdout.write(`Current time: ${date.stdout}`);

    lookup("www.google.com", {family: 4, all: true}, (err, ipaddrs) => {
        if (err) {
            // ipaddrs is undefined on failure
            console.error(`lookup: ${err.message}`);
            return;
        }
        console.log("IPv4 addresses associated with www.google.com:");
        ipaddrs.forEach((res) => {
            console.log(res.address);
        });
    });

    let portNumber = 0;
    if (process.argv.length == 3) {
        // Use the argument only if it's a whole number in [10000, 65535];
        // anything else (it used to wrap around via & 65535) falls back to
        // the default port
        const parsed = Number(process.argv[2]);
        if (Number.isInteger(parsed) && parsed >= 10000 && parsed <= 65535) {
            portNumber = parsed;
        }
    }

    // To connect to a server:
    // let client = createConnection(5000, "127.0.0.1", () => {});

    let server = createServer((socket: Socket) => {
        // A client resetting the connection emits "error" on the socket.
        // Without a listener, Node treats it as an uncaught exception and the
        // whole server exits.
        socket.on("error", (err: Error) => {
            console.error(`socket: ${err.message}`);
        });
        // Bound how long an idle client can hold its connection open
        socket.setTimeout(10000, () => {
            socket.destroy();
        });

        // The request can arrive in several "data" events, so buffer it until
        // the whole request line is here (capped at 4096 bytes), and only
        // then decide how to respond
        // use const client_message_bytes = Buffer.from(socket.read(4096)); to wait for all bytes
        let client_message_bytes = Buffer.alloc(0);
        let handled = false;
        const handleRequest = () => {
            if (handled) {
                return;
            }
            handled = true;
            let client_message = client_message_bytes.toString();
            let end = client_message.indexOf("\r\n");
            let request_line = end === -1 ? client_message : client_message.substring(0, end);
            // Only accepting HTTP GET requests
            if (!request_line.startsWith("GET")) {
                socket.end();
                return;
            }
            console.log(request_line);
            sendResponse(socket);
        };
        socket.on("data", (chunk: Buffer) => {
            // Once the request line has been handled, ignore anything else the
            // client sends; otherwise a client that keeps streaming (and so
            // never hits the idle timeout) grows this buffer without limit
            if (handled) {
                return;
            }
            client_message_bytes = Buffer.concat([client_message_bytes, chunk]);
            if (client_message_bytes.includes("\r\n") || client_message_bytes.length >= 4096) {
                handleRequest();
            }
        });
        // Client finished sending without a complete request line
        socket.on("end", handleRequest);
    });
    server.on("error", (err: Error) => {
        console.error(err);
        server.close(checkError);
    });
    if (portNumber >= 10000) {
        // SO_REUSEADDR is set by default
        server.listen(portNumber, "127.0.0.1", INT_MAX, () => { // "::1" for IPv6
            signalHandler(server);
        });
    } else {
        // SO_REUSEADDR is set by default
        server.listen(PORT_NUMBER, "127.0.0.1", INT_MAX, () => { // "::1" for IPv6
            signalHandler(server);
        });
    }
}

if (require.main === module) {
    main();
}
