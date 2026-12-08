#include<unistd.h>
#include<stdio.h>
#include<stdint.h>

//Type 1
struct message{
    uint16_t mesg_len;
    char rec_name[32];
    char send_name[32];
    char *mesg;
} __attribute__((packed));

//Type 2 => [CHANGEROOM]
struct changeRoom{
    uint8_t type;
    uint16_t room_num;
} __attribute__((packed));

//Type 4 => [PVPFIGHT]
struct pvpFight{
    uint8_t type;
    char target[32];
} __attribute__((packed));

//Type 5 => [LOOT]
struct loot{
    uint8_t type;
    char target[32];
} __attribute__((packed));

//Type 7 => action, sent by client [ERROR]
struct error{
    uint8_t code;
    uint16_t mesg_len;
    char *mesg;
} __attribute__((packed));

//Type 9 => [ROOM]
struct room{
    uint16_t room_num;
    char room_name[32];
    uint16_t desc_len;
    char *desc;
} __attribute__((packed));

//Type 10 => [CHARACTER]
struct character {
    char name[32];
    uint8_t flags;
    uint16_t attack;
    uint16_t defense;
    uint16_t regen;
    uint16_t health;
    uint16_t gold;
    uint16_t curr_room;
    uint16_t desc_len;
    char *desc;
    
} __attribute__((packed));

    //bit mask for character flags
enum FlagMask {
    ALIVE       = 1 << 7,
    JOIN_BATTLE = 1 << 6,
    MONSTER     = 1 << 5,
    STARTED     = 1 << 4,
    READY       = 1 << 3
};

//Type 11
struct game {
	uint16_t init_pts;
    uint16_t stat_lim;
    uint16_t desc_len;
	char *desc;
} __attribute__((packed));

//Type 13 => [CONNECTION]
struct connection{
    uint16_t room_num;
    char room_name[32];
    uint16_t desc_len;
    char *desc;

} __attribute__((packed));

//Type 14 => [VERSION]
struct version{
    uint8_t major;
    uint8_t minor;
    uint16_t ext_len;
} __attribute__((packed));