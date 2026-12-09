/*	To compile with emcc and proxy socket functionality, execute the command in the 'compile_lurklake_client.txt' file
		- emcc may need to be activated - for more on this:
			* https://emscripten.org/docs/getting_started/downloads.html
		
		- proxy socket functionality requires mutlithreading. for more on this:
			* https://emscripten.org/docs/porting/networking.html?highlight=networking#full-posix-sockets-over-websocket-proxy-server
	
	Naming Conventions (For lurklake_client.c and lurklake.html)
    	To help differentiate between HTML elements and program variables:
        	HTML element ids are written in snake_case
        	All other variables are written in camelCase
		
	Function details
		- getName() functions are called by JavaScript to get variables
		- setName() functions are called by JavaScript to update variables

		For most functions - 
			* 1 is returned on success, 0 on failure
*/

#include<sys/socket.h>
#include<sys/types.h>
#include<netinet/ip.h>
#include<netdb.h>
#include<arpa/inet.h>
#include<stdio.h>
#include<unistd.h>
#include<stdlib.h>
#include<stdarg.h>
#include<errno.h>
#include<pthread.h>

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%             LURK               %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
#include "lurklake_structs.h"

#define ERR_SIZE 3
#define GAME_SIZE 6
#define VER_SIZE 4
#define CHAR_SIZE 47
#define CONNECT_SIZE 36
#define ROOM_SIZE 36
#define MESG_SIZE 66
#define CHNG_RM_SIZE 3

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%          WebAssembly           %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
#include <emscripten.h>
#include <emscripten/websocket.h>
#include <emscripten/threading.h>
#include <emscripten/posix_socket.h>

static EMSCRIPTEN_WEBSOCKET_T bridgeSocket = 0;

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%           					   	Vector Details 					                 %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
struct char_vector{
	char (*names)[32];
	size_t allocatedSpace;
	size_t numElements;
};

void initVector(struct char_vector *v){
	v->names = malloc(32*2); //Allocate space for two room names
	v->allocatedSpace = 2; //allocatedSpace is the number of room names, not the number of bytes
	v->numElements = 0;
}

void pushBack(struct char_vector *v, char rm[32]){
	if(v->allocatedSpace <= v->numElements){
		v->allocatedSpace *= 2;
		v->names = realloc(v->names, v->allocatedSpace * 32);
	}
	strncpy(v->names[v->numElements++], rm, 32);
}

char *popBack(struct char_vector *v){
	if(v->numElements == 0)
		return "";

	return v->names[--v->numElements];
}

void deallocateVector(struct char_vector *v){
	free(v->names);
}

void resetVector(struct char_vector *v){
	deallocateVector(v);
	initVector(v);
}

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%           					   	HTML Functions 					                 %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
void outputToHTML(const char *div, char type, size_t bufSize, const char *format, ...){
	va_list args;
	va_start(args, format);

	char *output = (char *)malloc(bufSize);
	if(!output){
		printf("Failure to allocate string in outputToHTML()\n");
		return;
	}

	vsnprintf(output, bufSize, format, args);

	if(type == 'p'){
		if(!strcmp(div, "player_and_narr")){ 
			//make sure to scroll to the bottom of messages
			MAIN_THREAD_EM_ASM({
				let element = document.getElementById(UTF8ToString($0));
				let newP = document.createElement('p');
				newP.innerHTML = UTF8ToString($1);
				element.appendChild(newP);
				element.scrollTop = element.scrollHeight;
			}, div, output);
		}else{
			MAIN_THREAD_EM_ASM({
				let element = document.getElementById(UTF8ToString($0));
				let newP = document.createElement('p');
				newP.innerHTML = UTF8ToString($1);
				element.appendChild(newP);
			}, div, output);
		}
	}
	if(type == 't'){
		MAIN_THREAD_EM_ASM({
			document.getElementById(UTF8ToString($0)).innerHTML += UTF8ToString($1) + '<br>';
		}, div, output);
	}


	va_end(args);
    free(output);
}

void outputToMain(size_t bufSize, const char *format, ...){
	va_list args;
	va_start(args, format);

	char *output = (char *)malloc(bufSize);
	if(!output){
		printf("Failure to allocate string in outputToMain()\n");
		return;
	}

	int chars = vsnprintf(output, bufSize, format, args);
	output[chars] = '\0';

	MAIN_THREAD_EM_ASM({
		var element =  document.getElementById('main');
		element.value += UTF8ToString($0) + '\n';
		element.scrollTop = element.scrollHeight;

	}, output);

	va_end(args);
    free(output);
}

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%  				Connection (connect, disconnect) & Server Validation             %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
//Connection
uint16_t lurkPort = 0;
int lurkFD = 0;

EMSCRIPTEN_KEEPALIVE
void setPort(int var){ lurkPort = var; }

uint8_t disconnectRequested = 0;

EMSCRIPTEN_KEEPALIVE
void setDisconnectRequested(){ 
	// printf("Disconnect requested...\n");
	disconnectRequested = 1; 
}

//lurk details
struct game lurkGame = {0, 0, 0, 0};
uint8_t gameDescAllocated = 0;
struct version lurkVersion = {0, 0, 0};
uint8_t serverVersionExists = 1;

struct character lurkPlayer;
uint8_t characterCreated = 0;
uint8_t characterSent = 0;
uint8_t characterAccepted = 0;
uint8_t charDescAllocated = 0;
uint8_t characterReadyToStart = 0;
uint8_t lurkPlayerStarted = 0;
uint8_t startRequested = 0;

EMSCRIPTEN_KEEPALIVE
void setStartRequested(){ 
	printf("start requested...\n");
	startRequested = 1; 
}

int connectToLurk(struct sockaddr_in sad){
	//Set port
	sad.sin_port = htons(lurkPort);

	int skt = socket(AF_INET, SOCK_STREAM, 0);

	if( connect(skt, (struct sockaddr*)&sad, sizeof(sad)) ){
		printf("Failed to connect to port %d: %s\n", ntohs(sad.sin_port), strerror(errno));

		//Reset port
		lurkPort = 0;

		return 0;
	}

	lurkFD = skt;

	return 1;
}

int validateServer(int fd, int port){
	printf("validating server...\n");
	uint8_t type;

	if(recv(fd, &type, 1, MSG_WAITALL) != 1)
		goto readError;

	if(type == 14){
		printf("Received version...\n");

		if(recv(fd, &lurkVersion, VER_SIZE, MSG_WAITALL) != VER_SIZE)
			goto recvError;

		//We got a version, now we get a game
		if(recv(fd, &type, 1, MSG_WAITALL) != 1)
			goto readError;
		
		if(type == 11){
			printf("Received game after version...\n");

			if(recv(fd, &lurkGame, GAME_SIZE, MSG_WAITALL) != GAME_SIZE)
				goto recvError;

			lurkGame.desc = (char *)malloc(lurkGame.desc_len);
			if(!lurkGame.desc)
				goto allocError;

			gameDescAllocated = 1;

			if(recv(fd, lurkGame.desc, lurkGame.desc_len, MSG_WAITALL) != lurkGame.desc_len)
				goto recvError;

			goto valid;
		}else{
			outputToMain(77, "Error: We encountered some odd behavior from the server. We will disconnect.");
			return 0;
		}
	} 
	else if (type == 11){
		printf("Received game...\n");

		if(recv(fd, &lurkGame, GAME_SIZE, MSG_WAITALL) != GAME_SIZE)
			goto recvError;
		
		lurkGame.desc = malloc(lurkGame.desc_len + 1);
		if(!lurkGame.desc)
			goto allocError;
		lurkGame.desc[lurkGame.desc_len] = 0;
		
		gameDescAllocated = 1;

		if(recv(fd, lurkGame.desc, lurkGame.desc_len, MSG_WAITALL) != lurkGame.desc_len)
			goto recvError;

		if(recv(fd, &type, 1, MSG_WAITALL) != 1)
			goto readError;
		
		printf("Received type %d after game...\n", type);

		if(type == 14){
			printf("Received version after game...\n");

			if(recv(fd, &lurkVersion, VER_SIZE, MSG_WAITALL) != VER_SIZE)
				goto recvError;

			goto valid;
		}else{
			printf("Received no version after game...\n");
			serverVersionExists = 0;
			goto valid;
		}
	} else {
		outputToMain(46+1, "Received type %d, probably not a lurk server\n", type);
		return 0;
	}

valid:
	//Display version details
	if(serverVersionExists){
		// outputToMain(55+1+1+3, "Lurk server version: %d.%d and %d bytes of extensions.", lurkVersion.major, lurkVersion.minor, lurkVersion.ext_len);
		outputToHTML("version", 't', 72+1+1+3, "Connected to lurk server with version %d.%d and %d bytes of extensions.", lurkVersion.major, lurkVersion.minor, lurkVersion.ext_len);
	}
	else{
		// outputToMain(23, "Version 2.1 or earlier");
		outputToHTML("version", 't', 23, "Version 2.1 or earlier");
	}

	//Display connection details
	outputToHTML("connection", 't', 21+2, "isoptera.lcsc.edu:%d", port);

	//Display game details
	outputToMain(40+3+3+lurkGame.desc_len, "Initial points:  %d\tStat limit:  %d\n%s\n", lurkGame.init_pts, lurkGame.stat_lim, lurkGame.desc);

	MAIN_THREAD_EM_ASM({ 
		document.getElementById('init_input').style.display = 'none';
		document.getElementById('char_input').style.display = 'block';
		//Update initial points element
		document.getElementById('initial_points').innerHTML += " ";
		document.getElementById('initial_points').innerHTML += $0;
		document.getElementById('disconnect').style.display = 'block';
		initPoints = $0;
		remainingPoints = initPoints;
	}, lurkGame.init_pts);

	return 1;

readError:
	printf("Failed to read from the server\n");
	return 0;

recvError:
	printf("Failed to recv the full package from the server\n");
	return 0;

allocError:
	printf("Failed to allocate space\n");
	return 0;

}

int disconnectFromLurk(){
	//%%%%%%%%% Send LEAVE %%%%%%%%%
	uint8_t leaveType = 12;
	send(lurkFD, &leaveType, 1, 0);

	//%%%%%%%%% Deallocate %%%%%%%%%
	if(gameDescAllocated)
		free(lurkGame.desc);
	gameDescAllocated = 0;

	if(charDescAllocated)
		free(lurkPlayer.desc);
	charDescAllocated = 0;

	//%%%%%%%%% Shutdown %%%%%%%%%
	if(shutdown(lurkFD, SHUT_RDWR)){
		printf("Failed to shutdown connection to port %d: %s\n", lurkPort, strerror(errno));
		// return 0;
	}

	//%%%%%%%%% Reset Variables %%%%%%%%%
	lurkPort = 0;
	lurkFD = 0;

	disconnectRequested = 0;

	serverVersionExists = 1;

	lurkGame.init_pts = 0;
	lurkGame.stat_lim = 0;
	lurkGame.desc_len = 0;
	lurkGame.desc = 0;

	lurkVersion.major = 0;
	lurkVersion.minor = 0;
	lurkVersion.ext_len = 0;

	char *mt = "";
	strncpy(lurkPlayer.name, mt, 32);
	lurkPlayer.attack = 0;
	lurkPlayer.defense = 0;
	lurkPlayer.regen = 0;
	lurkPlayer.health = 0;
	lurkPlayer.desc_len = 0;
	if(charDescAllocated){
		free(lurkPlayer.desc);
		charDescAllocated = 1;
	}

	characterCreated = 0;
	characterSent = 0;
	characterAccepted = 0;
	characterReadyToStart = 0;
	lurkPlayerStarted = 0;


	//%%%%%%%%% Reset/Clear HTML Elements %%%%%%%%%

	MAIN_THREAD_EM_ASM({
		//characters div (npc)
		var element = document.getElementById('npc');
		element.innerHTML = null;
		var header = document.createElement('h1');
		header.innerText = 'NPCs';
		element.appendChild(header);

		//characters div (players)
		element = document.getElementById('player');
		element.innerHTML = null;
		header = document.createElement('h1');
		header.innerText = 'Players';
		element.appendChild(header);
	
		//messages div (player_and_narr)
		element = document.getElementById('player_and_narr');
		element.innerHTML = null;

		//messages current room p
		element = document.getElementById('current_room');
		element.innerHTML = null;

		//messages div (connections)
		element = document.getElementById('connections');
		element.innerHTML = null;

		//main div
		element = document.getElementById('main');
		element.value = null;
	
		//input div
		document.getElementById('char_input').style.display = 'none';
		document.getElementById('gen_input').style.display = 'none';
		document.getElementById('init_input').style.removeProperty('display');
		document.getElementById('disconnect').style.display = 'none';
		console.log('disconnected, hiding start');
        document.getElementById('start').style.display = 'none';
        document.getElementById('char_creation').reset();
        document.getElementById('char_creation').style.display = 'block';

		//initial points
		element = document.getElementById('initial_points');
		element.innerHTML = null;
		element.innerHTML = 'Initial Points:';
		
		//details div (connection)
		element = document.getElementById('connection');
		element.innerHTML = null;

		//details div (version)
		element = document.getElementById('version');
		element.innerHTML = null;

		//JS variables
		initPoints = 0;
		remainingPoints = initPoints;
		playerStarted = 0;

		mesgList = null;
		pvpList = null;
		lootList = null;
		connectList = null;
		allItems = null;
		actionButtoms = null;

		playerName = null;
		targetName = null;
		roomName = null;
	});

	return 1;
}

/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
%%%           					LurkLake Logic (heh)  					             %%
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
struct char_vector roomConnections;
struct char_vector playersInRoom;

uint8_t sendMesgRequested = 0;
uint8_t mesgContentsAllocated = 0;
uint8_t roomChangeRequested = 0;
uint8_t waitingForChangeRoomAccept = 0;
uint8_t pvpRequested = 0;
uint8_t lootRequested = 0;
uint8_t fightRequested = 0;			
struct message outgoingMessage;
struct changeRoom roomToChange = {2, 0};
struct pvpFight playerToFight = {4, 0};
struct loot playerToLoot = {5, 0};

EMSCRIPTEN_KEEPALIVE
uint8_t setSendMesgRequested(char *recipName, char *sendName, char *mesg){
	outgoingMessage.mesg_len = strlen(mesg);
	strncpy(outgoingMessage.rec_name, recipName, 32);
	strncpy(outgoingMessage.send_name, sendName, 32);

	outgoingMessage.mesg = (char *)malloc(outgoingMessage.mesg_len + 1);
	if(!outgoingMessage.mesg){
		printf("Error allocating space for message contents.\n");
		outgoingMessage.mesg_len = 0;
		char *mt = 0;
		strcpy(outgoingMessage.rec_name, mt);
		strcpy(outgoingMessage.send_name, mt);
		outputToMain(61, "An error occured creating message. Please try again");
		return 0;
	}
	outgoingMessage.mesg[outgoingMessage.mesg_len] = 0;
	mesgContentsAllocated = 1;

	strncpy(outgoingMessage.mesg, mesg, outgoingMessage.mesg_len);

	// MAIN_THREAD_EM_ASM({
	// 	console.log(UTF8ToString($0));
	// }, outgoingMessage.mesg);

	sendMesgRequested = 1;

	return 1;
}

EMSCRIPTEN_KEEPALIVE
void setLootRequested(char *name){ 
	strncpy(playerToLoot.target, name, 32); 
	lootRequested = 1;
}

EMSCRIPTEN_KEEPALIVE
void setPVPRequested(char *name){ 
	strncpy(playerToFight.target, name, 32);
	pvpRequested = 1;
}

EMSCRIPTEN_KEEPALIVE
void setFightRequested(){
	fightRequested = 1;
}

EMSCRIPTEN_KEEPALIVE
void setRoomChangeRequested(uint16_t rmNum){ 
	// printf("Room number requested: %d\n", rmNum);
	roomToChange.room_num =  rmNum;
	roomChangeRequested = 1; 
}

void sendCharacter(){
	// printf("Attemtpting to send character\n");
	ssize_t len;
	uint8_t type = 10;
	if((len = send(lurkFD, &type, 1, 0)) != 1)
		printf("Failed to send character type\n");

	if((len = send(lurkFD, &lurkPlayer, CHAR_SIZE, 0)) != CHAR_SIZE){
		printf("Failed to send character header\n");
	}
	// printf("len after character header = %zd\n", len);
	if((len = send(lurkFD, lurkPlayer.desc, lurkPlayer.desc_len, 0)) != lurkPlayer.desc_len){
		printf("Failed to send character description\n");
	}
	// printf("len after character description = %zd\n", len);

	characterSent = 1;

	MAIN_THREAD_EM_ASM({
		document.getElementById('start').style.display = 'block';
	});
}

int setCharacterStruct(char *name, uint8_t join_battle, uint16_t attk, uint16_t def, uint16_t regen, char *desc){
	
	// printf("In setCharacterStruct()\n");

	//Set by player
	strcpy(lurkPlayer.name, name);
	if(join_battle)
		lurkPlayer.flags = JOIN_BATTLE;
	lurkPlayer.attack = attk;
	lurkPlayer.defense = def;
	lurkPlayer.regen = regen;

	lurkPlayer.desc_len  = strlen(desc);
	lurkPlayer.desc = (char *)malloc(lurkPlayer.desc_len);
	if(!lurkPlayer.desc){
		printf("Error allocating space for character description.\n");
		char *mt = 0;
		strcpy(lurkPlayer.name, mt);
		lurkPlayer.attack = 0;
		lurkPlayer.defense = 0;
		lurkPlayer.regen = 0;
		lurkPlayer.desc_len = 0;
		outputToMain(61, "An error occured during character creation. Please try again");
		return 0;
	}

	charDescAllocated = 1;
	
	strncpy(lurkPlayer.desc, desc, lurkPlayer.desc_len);

	characterCreated = 1;

	//Disregarded by server
	lurkPlayer.health = 0;
	lurkPlayer.gold = 0;
	lurkPlayer.curr_room = 0;

	//Really no reason for this to stay here besides 'I don't want to type it again if I decide I want to use it again.'
	// printf("Program - Type: %d\n", lurkPlayer.type);
	// printf("Program - Player name: %s\n", lurkPlayer.name);
	// printf("Program - flags: %d\n", lurkPlayer.flags);
	// printf("Program - attack: %d\n", lurkPlayer.attack);
	// printf("Program - defense: %d\n", lurkPlayer.defense);
	// printf("Program - regen: %d\n", lurkPlayer.regen);
	// printf("Program - health: %d\n", lurkPlayer.health);
	// printf("Program - gold: %d\n", lurkPlayer.gold);
	// printf("Program - curr_room: %d\n", lurkPlayer.curr_room);
	// printf("Program - desc_len: %d\n", lurkPlayer.desc_len);
	// printf("Program - desc: %s\n", lurkPlayer.desc);
	// printf("Program - desc[0]: %c\n", lurkPlayer.desc[0]);
	// printf("Program - desc[1]: %c\n", lurkPlayer.desc[1]);

	return 1;
}

void sendStart(){
	uint8_t startType = 6;
	if(send(lurkFD, &startType, 1, 0) != 1){
		printf("Failed to send start the server.\n");
		outputToMain(54, "Error sending start game signal to server. Try again.");
	}

	startRequested = 0;
}

void sendMesg(){
	uint8_t mesgType = 1;
	if(send(lurkFD, &mesgType, 1, 0) != 1){
		printf("Failed to send message type to the server.\n");
		outputToMain(54, "Error sending message signal to server. Try again.");
		return;
	}
	if(send(lurkFD, &outgoingMessage, MESG_SIZE, 0) != MESG_SIZE){
		printf("Failed to send message header to the server.\n");
		outputToMain(54, "Error sending message signal to server. Try again.");
		return;
	}
	if(send(lurkFD, outgoingMessage.mesg, outgoingMessage.mesg_len, 0) != outgoingMessage.mesg_len){
		printf("Failed to send message the server.\n");
		outputToMain(54, "Error sending message signal to server. Try again.");
		return;
	}

	outputToHTML("player_and_narr", 'p', 15 + 32 + 32 + outgoingMessage.mesg_len, "%s (to %s): %s", outgoingMessage.send_name, outgoingMessage.rec_name, outgoingMessage.mesg);

	//Check for accept or error

	sendMesgRequested = 0;
}

//Send PVP
void sendPVP(){
	if(send(lurkFD, &playerToFight.type, 1, 0) != 1){
		printf("Failed to send PVP type to the server.\n");
		outputToMain(54, "Error sending PVP signal to server. Try again.");
		return;
	}
	if(send(lurkFD, playerToFight.target, 32, 0) != 32){
		printf("Failed to send PVP target to the server.\n");
		outputToMain(54, "Error sending PVP signal to server. Try again.");
		return;
	}

	pvpRequested = 0;
}

//Send LOOT
void sendLoot(){
	if(send(lurkFD, &playerToLoot.type, 1, 0) != 1){
		printf("Failed to send LOOT type to the server.\n");
		outputToMain(54, "Error sending loot signal to server. Try again.");
		return;
	}
	if(send(lurkFD, playerToLoot.target, 32, 0) != 32){
		printf("Failed to send LOOT target to the server.\n");
		outputToMain(54, "Error sending loot signal to server. Try again.");
		return;
	}

	lootRequested = 0;
}

//Send CHANGEROOM
void sendChangeRoom(){
	if(send(lurkFD, &roomToChange, CHNG_RM_SIZE, 0) != CHNG_RM_SIZE){
		printf("Failed to send CHANGEROOM to the server.\n");
		outputToMain(54, "Error sending change room signal to server. Try again.");
	}

	roomChangeRequested = 0;
	waitingForChangeRoomAccept = 1;
}

//Send FIGHT
void sendFight(){
	uint8_t fightType = 3;
	if(send(lurkFD, &fightType, 1, 0) != 1){
		printf("Failed to send FIGHT to the server.\n");
		outputToMain(54, "Error sending fight signal to server. Try again.");
	}

	fightRequested = 0;
}

void *listenLurkThread(void *param){
	initVector(&roomConnections);
	initVector(&playersInRoom);

	uint8_t type;
	while(!disconnectRequested){
again:
		if(recv(lurkFD, &type, 1, MSG_WAITALL) < 1)
			goto readFail;

		//MESSAGE - Type 1
		if(type == 1){
			struct message mesg;
			if(recv(lurkFD, &mesg, MESG_SIZE, MSG_WAITALL) != MESG_SIZE){
				printf("Failed to receive message header.\n");
				outputToMain(68, "The server sent us a message - but there was an error receiving it.");
				goto again;
			}

			mesg.mesg = (char *)malloc(mesg.mesg_len + 1);
			if(!mesg.mesg){
				printf("Failed to allocate space for server message.\n");
				outputToMain(46, "The server sent us a message - but we encountered an error and cannot display the message.\n");
				//Maybe output the header we did get?
				goto again;
			}
			mesg.mesg[mesg.mesg_len] = 0;

			if(recv(lurkFD, mesg.mesg, mesg.mesg_len, MSG_WAITALL) != mesg.mesg_len){
				printf("Failed to receive message contents.\n");
				outputToMain(68, "The server sent us a message - but there was an error receiving it.");
				goto again;
			}

			outputToHTML("player_and_narr", 'p', 7 + 32 + mesg.mesg_len, "%s: %s", mesg.send_name, mesg.mesg);
		}

		//ERROR - Type 7
		if(type == 7){
			struct error er;
			if(recv(lurkFD, &er, ERR_SIZE, MSG_WAITALL) != ERR_SIZE)
				goto readFail;

			printf("Error (type %d) from LurkServer\n", er.code);

			er.mesg = (char *)malloc(er.mesg_len + 1);
			if(!er.mesg){
				printf("Failed to allocate space for the error message.\n");
				outputToMain(117, "Received an error from the server of type %d - but there we encountered an error and cannot print the error message.", er.code);
				goto again;
			}
			er.mesg[er.mesg_len] = 0;

			if(recv(lurkFD, er.mesg, er.mesg_len, MSG_WAITALL) != er.mesg_len){
				printf("Failed to receive the error message from the server.\n");
				outputToMain(117, "Received an error from the server of type %d - but there we encountered an error and cannot print the error message.", er.code);
				goto readFail;
			}

			if(!characterAccepted){
				if(er.code == 4){ //Stat error
					outputToMain(10 + er.mesg_len, "Error: %s", er.mesg);
					outputToMain(54, "Please enter different character stats and try again.\n");

					char *mt = "";
					strncpy(lurkPlayer.name, mt, 32);
					lurkPlayer.flags = 0;
					lurkPlayer.attack = 0;
					lurkPlayer.defense = 0;
					lurkPlayer.regen = 0;
					lurkPlayer.desc_len = 0;
					if(charDescAllocated){
						free(lurkPlayer.desc);
						charDescAllocated = 0;
					}

					characterCreated = 0;
					characterSent = 0;
					characterAccepted = 0;

					MAIN_THREAD_EM_ASM({
						document.getElementById('char_creation').reset();
					});

					goto again;
				}
			}

			if(startRequested){
				if(er.code == 5){
					printf("We likely attempted to start too early...\n");
				}
			}

			outputToMain(10 + er.mesg_len, "Error: %s", er.mesg);
			goto again;
		}

		//ACCEPT - Type 8
		if(type == 8){
			uint8_t acceptType;
			if(recv(lurkFD, &acceptType, 1, MSG_WAITALL) != 1)
				goto readFail;

			if(!characterAccepted){
				if(acceptType == 10){
					characterAccepted = 1;

					MAIN_THREAD_EM_ASM({
						playerName = UTF8ToString($0);
						document.getElementById('char_creation').style.display = 'none';
						console.log('showing start button (after char accepted)...');
						document.getElementById('start').style.display = 'block';
					}, lurkPlayer.name);

					characterReadyToStart = 1;
				}
			}
		}

		//ROOM - Type 9
		if(type == 9){
			if(!lurkPlayerStarted){
				MAIN_THREAD_EM_ASM({
        			document.getElementById('char_input').style.display = 'none';
			        document.getElementById('gen_input').style.display = 'block';

					playerStarted = 1;

					let playerPara = document.getElementById('player_character');
					playerPara.innerHTML = null;
					playerPara.innerHTML = UTF8ToString($0) + ' - Gold: ' + $1 + ' Health: ' + $2 + '<br>Attack: ' + $3 + ' Defense: ' + $4 + ' Regen: ' + $5;
				}, lurkPlayer.name, lurkPlayer.gold, lurkPlayer.health, lurkPlayer.attack, lurkPlayer.defense, lurkPlayer.regen);
				
				lurkPlayerStarted = 1;
			}

			if(waitingForChangeRoomAccept){
				MAIN_THREAD_EM_ASM({
					document.getElementById('connections').innerHTML = null;
					document.getElementById('current_room').innerHTML = null; 

					//characters div (npc)
					var element = document.getElementById('npc');
					element.innerHTML = null;
					var header = document.createElement('h1');
					header.innerText = 'NPCs';
					element.appendChild(header);

					//characters div (players)
					element = document.getElementById('player');
					element.innerHTML = null;
					header = document.createElement('h1');
					header.innerText = 'Players';
					element.appendChild(header);
				});

				waitingForChangeRoomAccept = 0;
			}

			struct room currentRoom;
			if(recv(lurkFD, &currentRoom, ROOM_SIZE, MSG_WAITALL) != ROOM_SIZE){
				printf("Failed to receive the room header\n");
				outputToMain(62, "The server sent our current room and we could not receive it.");
				goto again;
			}

			currentRoom.desc = (char *)malloc(currentRoom.desc_len + 1);
			if(!currentRoom.desc){
				printf("Failed to allocate space for the current room description\n");
				outputToMain(123, "The server tried to send details about the current room - but we encountered an error and cannot show the description.");
			}
			currentRoom.desc[currentRoom.desc_len] = 0;

			if(recv(lurkFD, currentRoom.desc, currentRoom.desc_len, MSG_WAITALL) != currentRoom.desc_len){
				printf("Failed to receive current room description\n");
				outputToMain(62, "The server sent our current room and we could not receive it.");
				goto again;
			}

			outputToHTML("current_room", 't', 17 + 32, "Currently in: %s", currentRoom.room_name);
			outputToMain(28 + 32 + currentRoom.desc_len, "Currently in room: %s -\n\t%s\n", currentRoom.room_name, currentRoom.desc);

		}

		//CHARACTER - Type 10
		if(type == 10){
			if(!lurkPlayerStarted){
				MAIN_THREAD_EM_ASM({
					console.log('hding char_input');
        			document.getElementById('char_input').style.display = 'none';
					console.log('showing start');
			        document.getElementById('start').style.display = 'block';

					playerStarted = 1;

					let playerPara = document.getElementById('player_character');
					playerPara.innerHTML = UTF8ToString($0) + ' - Gold: ' + $1 + ' Health: ' + $2 + '<br>Attack: ' + $3 + ' Defense: ' + $4 + ' Regen: ' + $5;
				}, lurkPlayer.name, lurkPlayer.gold, lurkPlayer.health, lurkPlayer.attack, lurkPlayer.defense, lurkPlayer.regen);

				lurkPlayerStarted = 1;
			}

			if(waitingForChangeRoomAccept){
				MAIN_THREAD_EM_ASM({
					document.getElementById('connections').innerHTML = null;
					document.getElementById('current_room').innerHTML = null; 

					//characters div (npc)
					var element = document.getElementById('npc');
					element.innerHTML = null;
					var header = document.createElement('h1');
					header.innerText = 'NPCs';
					element.appendChild(header);

					//characters div (players)
					element = document.getElementById('player');
					element.innerHTML = null;
					header = document.createElement('h1');
					header.innerText = 'Players';
					element.appendChild(header);
				});

				waitingForChangeRoomAccept = 0;
			}

			struct character servChar;
			if(recv(lurkFD, &servChar, CHAR_SIZE, MSG_WAITALL) != CHAR_SIZE){
				printf("Failed to receive character header\n");
				outputToMain(72, "The server tried to send a character - there was an error receiving it.");
			}

			servChar.desc = (char *)malloc(servChar.desc_len + 1);
			if(recv(lurkFD, servChar.desc, servChar.desc_len, MSG_WAITALL) != servChar.desc_len){
				printf("Failed to receive the character description.\n");
				outputToMain(72, "The server tried to send a character - there was an error receiving it.");
			}
			servChar.desc[servChar.desc_len] = 0;

			if(servChar.flags & MONSTER){
				outputToHTML("npc", 'p', 32, "%s", servChar.name);
				outputToMain(15+ 32 + servChar.desc_len, "ENEMY: %s - %s\n", servChar.name, servChar.desc);
				goto again;

			}else if(servChar.flags & STARTED){
				if(!strcmp(servChar.name, lurkPlayer.name)){ //The server is updating us about our character
					lurkPlayer = servChar;

					MAIN_THREAD_EM_ASM({//Update about ourselves
						playerName = UTF8ToString($0);
						let playerPara = document.getElementById('player_character');
						playerPara.innerHTML = null;
						playerPara.innerHTML = UTF8ToString($0) + ' - Gold: ' + $1 + ' Health: ' + $2 + '<br>Attack: ' + $3 + ' Defense: ' + $4 + ' Regen: ' + $5;
					}, lurkPlayer.name, lurkPlayer.gold, lurkPlayer.health, lurkPlayer.attack, lurkPlayer.defense, lurkPlayer.regen);

					goto again;
				}

				outputToHTML("player", 'p', 32, "%s", servChar.name);
				outputToMain(16 + 32 + servChar.desc_len, "PLAYER: %s: %s\n", servChar.name, servChar.desc);

				pushBack(&playersInRoom, servChar.name);

				MAIN_THREAD_EM_ASM({
					// console.log('Added ' + UTF8ToString($0) + ' to the players div');
					let element1 = document.getElementById('plyrs_to_mesg');
					let element2 = document.getElementById('plyrs_to_pvp');
					let element3 = document.getElementById('plyrs_to_loot');

					let listItem1 = document.createElement('li');
					listItem1.id = UTF8ToString($0) + '_mesg';
					let listItem2 = document.createElement('li');
					listItem2.id = UTF8ToString($0) + '_pvp';
					let listItem3 = document.createElement('li');
					listItem3.id = UTF8ToString($0) + '_loot';

					listItem1.innerHTML = UTF8ToString($0);
					listItem2.innerHTML = UTF8ToString($0);
					listItem3.innerHTML = UTF8ToString($0);
					element1.appendChild(listItem1);
					element2.appendChild(listItem2);
					element3.appendChild(listItem3);

					styleTargets();
					addFunctionsToTargets();
				}, servChar.name);

				goto again;

			}else if(!(servChar.flags & STARTED)){
				if(!strcmp(servChar.name, lurkPlayer.name)){ //The server is updating us about our character
					lurkPlayer = servChar;

					MAIN_THREAD_EM_ASM({//update about ourselves
						playerName = UTF8ToString($0);
						let playerPara = document.getElementById('player_character');
						playerPara.innerHTML = null;
						playerPara.innerHTML = UTF8ToString($0) + ' - Gold: ' + $1 + ' Health: ' + $2 + '<br>Attack: ' + $3 + ' Defense: ' + $4 + ' Regen: ' + $5;
					}, lurkPlayer.name, lurkPlayer.gold, lurkPlayer.health, lurkPlayer.attack, lurkPlayer.defense, lurkPlayer.regen);

					goto again;
				}

				if(servChar.flags & !READY){
					MAIN_THREAD_EM_ASM({
						// console.log('Removing ' + UTF8ToString($0) + ' from the players div');
						let mesg_id = UTF8ToString($0) + '_mesg';
						console.log('mesg_id: ' + mesg_id);
						document.getElementById(mesg_id).remove();

						let pvp_id = UTF8ToString($0) + '_pvp';
						document.getElementById(pvp_id).remove();

						let loot_id = UTF8ToString($0) + '_loot';
						document.getElementById(loot_id).remove();
					}, servChar.name);

					goto again;
				}

				outputToHTML("npc", 'p', 32, "%s", servChar.name);
				outputToMain(15+ 32 + servChar.desc_len, "NPC: %s - %s\n", servChar.name, servChar.desc);
				goto again;
			}

		}

		//CONNECTION - Type 13
		if(type == 13){
			struct connection connect;
			if(recv(lurkFD, &connect, CONNECT_SIZE, MSG_WAITALL) != CONNECT_SIZE){
				printf("Failed to receive a connection header.\n");
				outputToMain(91, "The server tried to send details about a connected room - there was an error receiving it.");
			}

			connect.desc = (char *)malloc(connect.desc_len + 1);
			if(!connect.desc){
				printf("Error allocating space for a connection description.\n");
				outputToMain(91, "The server tried to send details about a connected room - there was an error receiving it.");
			}
			connect.desc[connect.desc_len] = 0;

			if(recv(lurkFD, connect.desc, connect.desc_len, MSG_WAITALL) != connect.desc_len){
				printf("Failed to receive a conneciton description.\n");
				outputToMain(91, "The server tried to send details about a connected room - there was an error receiving it.");
			}

			pushBack(&roomConnections, connect.room_name);

			outputToMain(20 + 32 + connect.desc_len, "Connection: %s -\n\t%s\n", connect.room_name, connect.desc);
			outputToHTML("connections", 'p',  32, "%s", connect.room_name);

			MAIN_THREAD_EM_ASM({
        		styleTargets();
				addFunctionsToTargets();

				connections.push({
					key: UTF8ToString($0),
					value: $1
				});

				// console.log(JSON.stringify(connections));

			}, connect.room_name, connect.room_num);
		}
	}

readFail:
	printf("Failed to read from the server.\n");

exit:
	return 0;
}

EMSCRIPTEN_KEEPALIVE
int main(){
	#ifdef __EMSCRIPTEN__
	bridgeSocket = emscripten_init_websocket_to_posix_socket_bridge("ws://localhost:8080");
	// Synchronously wait until connection has been established.
	uint16_t readyState = 0;
	do {
		emscripten_websocket_get_ready_state(bridgeSocket, &readyState);
		emscripten_thread_sleep(100);
	} while (readyState == 0);
	#endif

	struct sockaddr_in sad;
	sad.sin_addr.s_addr = inet_addr("74.118.22.194");
	sad.sin_family = AF_INET;

	int fnctRes;

	while(1){
wait_for_port:		
		while(!lurkPort){ //Wait until the user has provided the port they want to connect to
			sleep(1);
		}

		//Connects to the server, sets the global lurkFD variable
		fnctRes = connectToLurk(sad);
		if(!fnctRes){
			outputToMain(50, "An error occured while connecting to this server.");
			goto wait_for_port;
		}

		//Start server logic
		fnctRes = validateServer(lurkFD, lurkPort);
		if(!fnctRes){
			outputToMain(65, "This does not appear to be a valid Lurk server. Disconnecting...");
			goto disconnect;
		}

		pthread_t llt;
		pthread_create(&llt, 0, listenLurkThread, 0);

		/*%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%% User Input Thread %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%*/
		while(!disconnectRequested){
			if(characterCreated && !characterSent)
				sendCharacter();

			if(characterReadyToStart && startRequested)
				sendStart();

			if(sendMesgRequested)
				sendMesg();

			if(roomChangeRequested)
				sendChangeRoom();
			
			if(pvpRequested)
				sendPVP();

			if(lootRequested)
				sendLoot();

			if(fightRequested)
				sendFight();
		}

disconnect:
		fnctRes = disconnectFromLurk();
		if(!fnctRes){
			outputToMain(68, "An error occured while shutting down the connection to this server.");
			return 0; //not sure yet how this behaves with KEEP_ALIVE - the goal is to shut down the program and restart it to remove any saved data
		}
	}
	return 0;
}
