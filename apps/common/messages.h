// SPDX-License-Identifier: GPL-2.0-only
#ifndef YAMA_MESSAGES_H
#define YAMA_MESSAGES_H

#include <stdint.h>

#define MESSAGE_TEXT 2681
#define MESSAGE_LIMIT 512

/* MESSAGE_SENT: delivered (incoming ones are stored as sent); UNCONFIRMED: no delivery report yet */
enum{MESSAGE_PENDING,MESSAGE_SENT,MESSAGE_UNCONFIRMED,MESSAGE_FAILED};
struct message{uint32_t magic,outgoing,status;uint64_t time;char number[24],body[MESSAGE_TEXT],id[48];
	uint8_t type,refs,ref[10];uint16_t delivered;uint8_t report;};
int messages_load(struct message *list,int capacity);
bool message_save(struct message *message);
void message_merge(struct message *message);
bool message_sender(const char *number);
unsigned message_type(const char *number);
#endif
