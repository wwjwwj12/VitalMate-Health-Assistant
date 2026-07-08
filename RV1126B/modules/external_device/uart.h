#ifndef _UART_H_
#define _UART_H_

#include <stdint.h>

class Uart_Manager {
private:
    int fd;           // 文件描述符，-1表示未打开
    char* dev_name;   // 设备名
    
public:
    // 构造函数：初始化串口
    // 参数: dev - 设备名如"/dev/ttyS2", baudrate - 波特率如115200
    Uart_Manager(const char* dev, int baudrate);
    Uart_Manager(){}
    // 析构函数：自动关闭串口
    ~Uart_Manager();
    
    // 写入数据
    // 参数: data - 数据, len - 长度
    // 返回: 实际写入的字节数，-1表示失败
    int write(uint8_t* data, int len);
    
    // 读取数据（阻塞，直到读到数据或超时）
    // 参数: buf - 接收缓冲区, len - 缓冲区大小, timeout_ms - 超时时间(毫秒)
    // 返回: 实际读取的字节数，-1表示失败，0表示超时
   int read(uint8_t* buf, int len);
    
    // 检查串口是否已打开
    bool isOpen() { return fd >= 0; }
};

#endif