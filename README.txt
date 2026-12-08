RE: Web Client for Lurk Servers
Author: Anna "Anestasha" Steffens 

lurklake_client.c
    The command used to compile this project can be found in compile_lurklake_client.txt
        - may need to activate emcc; for more on this:
            * https://emscripten.org/docs/getting_started/downloads.html
        
        - proxy socket functionality requires mutlithreading. for more on this:
            * https://emscripten.org/docs/porting/networking.html?highlight=networking#full-posix-sockets-over-websocket-proxy-server

lurklake.html
    To avoid SharedArrayBuffer errors (resulting from multithreading), the following line must be added to the head section of the page
        <script src="coi-serviceworker.js"></script>
    
    Must be served using a local webserver. For more information: 
      *https://emscripten.org/docs/getting_started/Tutorial.html#generating-html

Naming Conventions (For lurklake_client.c and lurklake.html)
    To help differentiate between HTML elements and program variables:
        HTML element ids are written in snake_case
        All other variables are written in camelCase

lite_lurkserv_anestasha.cpp 
    - LurkLake has stopped using this for testing
    - lite version of my lurk server that only sends a version and a game. It then waits for the client to read 0 or to send LEAVE.
        - a readlen of 0 or a LEAVE result in the same action, exlcuding a print statement if a LEAVE is sent
