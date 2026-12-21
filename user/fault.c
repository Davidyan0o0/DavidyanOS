int main(void)
{
    /* The linked kernel is supervisor-only, even with a user CR3 active. */
    return *(volatile unsigned char*)0x00100000;
}
