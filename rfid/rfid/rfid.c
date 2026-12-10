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

    bool reader1 = 0;
    bool reader2 = 0;
    bool reader3 = 0;

    PCD_SPI_Init();

    PCD_Init(mfrc1, spi0, cs_pin_1);
    sleep_ms(1000);
    PCD_Init(mfrc2, spi1, cs_pin_2);
    sleep_ms(1000);
    PCD_Init(mfrc3, spi1, cs_pin_3);  
    sleep_ms(1000);

    gpio_init(28);
    gpio_set_dir(28, GPIO_OUT);

    gpio_init(22);
    gpio_set_dir(22, GPIO_OUT);


    gpio_init(21);
    gpio_set_dir(21, GPIO_OUT);
    

    while(1) {

        bool p1, p2, p3;

        //Wait for new card
        printf("Waiting for card\n\r");
        while(!(p1 = PICC_IsNewCardPresent(mfrc1)) && !(p2 = PICC_IsNewCardPresent(mfrc2)) 
        && !(p3 = PICC_IsNewCardPresent(mfrc3)));
       
        
        //Select the card
        printf("Reading card\n\r");

        if(p1){
            PICC_ReadCardSerial(mfrc1);
        }
        if(p2){
            PICC_ReadCardSerial(mfrc2);
        }
        if(p3){
            PICC_ReadCardSerial(mfrc3);
        }
        

        //Show UID on serial monitor
        // printf("PICC dump: \n\r");
        // PICC_DumpToSerial(mfrc1, &(mfrc1->uid));


        //Authorization with uid
        printf("Uid tag 1 is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc1->uid.uidByte[i]);
        } printf("\n\r");

        printf("Uid tag 2 is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc2->uid.uidByte[i]);
        } printf("\n\r");

        printf("Uid tag 3 is: ");
        for(int i = 0; i < 4; i++) {
            printf("%x ", mfrc3->uid.uidByte[i]);
        } printf("\n\r");
        
        
        if(memcmp(mfrc1->uid.uidByte, tag1, 4) == 0) {
            printf("Authentication Tag 1 Success\n\r");
            gpio_put(21, 1);
            reader1 = 1;
        } else {
            printf("Authentication Tag 1 Failed\n\r");
            gpio_put(21, 0);
        }

        if(memcmp(mfrc2->uid.uidByte, tag2, 4) == 0) {
            printf("Authentication Tag 2 Success\n\r");
            gpio_put(22, 1);
            reader2 = 1;
        } else {
            printf("Authentication Tag 2 Failed\n\r");
            gpio_put(22, 0);
        }

        if(memcmp(mfrc3->uid.uidByte, tag3, 4) == 0) {
            printf("Authentication Tag 3 Success\n\r");
            gpio_put(28, 1);
            reader3 = 1;
        } else {
            printf("Authentication Tag 3 Failed\n\r");
            gpio_put(28, 0);
        }

    }
}