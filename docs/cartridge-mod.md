# How to prepare your XBAND modem for serial connection

**Dump the ROM first**, while the cartridge is still untouched, for example with [xband_sak](https://github.com/g0-07/xband_sak). You need the dump for the [patch](../README.md).

1. **! Carefully !** lift pin 18 (TXD) and pin 29 (RXD) on the Rockwell modem IC and connect wires to the lifted pins. They are needed to restore modem functionality.

    ![Pins 18 and 29 of the Rockwell modem IC](images/step1.png)

2. Connect a wire on pin 29 on the FRED IC. This wire will be the RX line for serial connection (For me it was easier to avoid soldering under the lifted pins.)

    ![Pin 29 of the FRED IC](images/step2.png)

3. Connect a wire on the solder pad above the R10 label. This wire will be the TX line for serial connection.

    ![Solder pad above R10](images/step3.png)

4. Connect a wire on the battery ground pad.

    ![Battery ground pad](images/step4.png)

5. Connect the wires to a pin header, correct ordering gives the possibility to add a jumper on RX and TX to get modem functionality back.

    ![Pin header](images/step5.png)

6. Replace the ROM with a flash ROM which contains your patched dump. Or you can use [xband_sak](https://github.com/g0-07/xband_sak) to flash AM29F400BB/BT with the use of an Everdrive. Don't forget the two missing 10kΩ SMD resistors!

7. Fix everything, for example with hot glue.

    ![The finished cartridge](images/step6.png)
