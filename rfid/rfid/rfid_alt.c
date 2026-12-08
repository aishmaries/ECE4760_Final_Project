#include "MFRC522.h"

void main() {
    stdio_init_all();

     // Declare card UID's
    uint8_t tag1[] = {0xF1, 0xDA, 0x00, 0xA4};
    uint8_t tag2[] = {0x21, 0x9B, 0x0F, 0xA4};
    uint8_t tag3[] = {0x81, 0x5F, 0x1C, 0xA4};


    MFRC522Ptr_t mfrc1 = MFRC522_Init(cs_pin_1, spi0);
    MFRC522Ptr_t mfrc2 = MFRC522_Init(cs_pin_2, spi1);
    MFRC522Ptr_t mfrc3 = MFRC522_Init(cs_pin_3, spi1);

    PCD_SPI_Init();

    PCD_Init(mfrc1, spi0, cs_pin_1);
    sleep_ms(2000);
    PCD_Init(mfrc2, spi1, cs_pin_2);
    sleep_ms(2000);
    PCD_Init(mfrc3, spi1, cs_pin_3);   
    sleep_ms(2000);


    // char test_result = PCD_SelfTest(mfrc);

    // if (test_result == 0) {
    //     printf("Self Test:  SUCCESS");
    // } else {
    //     printf("Self Test: FAILED");
    // }

    while(1) {

        //Wait for new card
        printf("Waiting for card\n\r");
        while(!PICC_IsNewCardPresent(mfrc1));
        //Select the card
        printf("Selecting card\n\r");
        PICC_ReadCardSerial(mfrc1);

        //Show UID on serial monitor
        printf("PICC dump: \n\r");
        PICC_DumpToSerial(mfrc1, &(mfrc1->uid));

        //Authorization with uid
        printf("Uid is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc1->uid.uidByte[i]);
        } printf("\n\r");

        if(memcmp(mfrc1->uid.uidByte, tag1, 4) == 0) {
            printf("Authentication Success\n\r");
        } else {
            printf("Authentication Failed\n\r");
        }

        //Wait for new card
        printf("Waiting for card\n\r");
        while(!PICC_IsNewCardPresent(mfrc2));
        //Select the card
        printf("Selecting card\n\r");
        PICC_ReadCardSerial(mfrc2);

        //Show UID on serial monitor
        printf("PICC dump: \n\r");
        PICC_DumpToSerial(mfrc2, &(mfrc2->uid));

        //Authorization with uid
        printf("Uid is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc2->uid.uidByte[i]);
        } printf("\n\r");

        if(memcmp(mfrc2->uid.uidByte, tag1, 4) == 0) {
            printf("Authentication Success\n\r");
        } else {
            printf("Authentication Failed\n\r");
        }

        //Wait for new card
        printf("Waiting for card\n\r");
        while(!PICC_IsNewCardPresent(mfrc3));
        //Select the card
        printf("Selecting card\n\r");
        PICC_ReadCardSerial(mfrc3);

        //Show UID on serial monitor
        printf("PICC dump: \n\r");
        PICC_DumpToSerial(mfrc3, &(mfrc3->uid));

        //Authorization with uid
        printf("Uid is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc3->uid.uidByte[i]);
        } printf("\n\r");

        if(memcmp(mfrc3->uid.uidByte, tag1, 4) == 0) {
            printf("Authentication Success\n\r");
        } else {
            printf("Authentication Failed\n\r");
        }
    }
}