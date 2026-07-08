#include "uart.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/select.h>
#include <errno.h>

// 波特率转换
static int get_baudrate(int baudrate) {
    switch(baudrate) {
        case 9600:   return B9600;
        case 19200:  return B19200;
        case 38400:  return B38400;
        case 57600:  return B57600;
        case 115200: return B115200;
        case 230400: return B230400;
        case 460800: return B460800;
        case 921600: return B921600;
        default:     return B115200;
    }
}

Uart_Manager::Uart_Manager(const char* dev, int baudrate) {
    fd = -1;
    
    // 1. 打开串口
    fd = open(dev, O_RDWR | O_NOCTTY);
    if (fd < 0) {
        perror("open");
        return;
    }
    
    // 2. 配置串口参数
    struct termios opt;
    tcgetattr(fd, &opt);
    
    // 设置波特率
    int speed = get_baudrate(baudrate);
    cfsetispeed(&opt, speed);
    cfsetospeed(&opt, speed);
    
    // 8数据位，1停止位，无校验
    opt.c_cflag |= (CLOCAL | CREAD);   // 启用接收
    opt.c_cflag &= ~CSIZE;
    opt.c_cflag |= CS8;                // 8数据位
    opt.c_cflag &= ~CSTOPB;            // 1停止位
    opt.c_cflag &= ~PARENB;            // 无校验
    
    // 关闭流控
    opt.c_iflag &= ~(IXON | IXOFF | IXANY);
    
    // 原始输入模式（不处理特殊字符）
    opt.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    opt.c_oflag &= ~OPOST;
    
    // 设置读取参数：VMIN=0, VTIME=0 这样read会立即返回
    opt.c_cc[VMIN] = 0;
    opt.c_cc[VTIME] = 0;
    
    // 应用配置
    tcflush(fd, TCIFLUSH);
    if (tcsetattr(fd, TCSANOW, &opt) < 0) {
        perror("tcsetattr");
        close(fd);
        fd = -1;
        return;
    }
    
    printf("UART initialized: %s at %d baud\n", dev, baudrate);
}

Uart_Manager::~Uart_Manager() {
    if (fd >= 0) {
        close(fd);
        printf("UART closed\n");
    }
}

int Uart_Manager::write(uint8_t* data, int len) {
    if (fd < 0) return -1;
    return ::write(fd, data, len);
}

int Uart_Manager::read(uint8_t* buf, int len) {
    if (fd < 0) return -1;
    
    // fd_set readfds;
    // struct timeval tv;
    
    // FD_ZERO(&readfds);
    // FD_SET(fd, &readfds);
    
    // tv.tv_sec = timeout_ms / 1000;
    // tv.tv_usec = (timeout_ms % 1000) * 1000;
    
    // int ret = select(fd + 1, &readfds, NULL, NULL, &tv);
    
    // if (ret < 0) return -1;      // 错误
    // if (ret == 0) return 0;       // 超时，无数据
    
    // 有数据可读
    return ::read(fd, buf, len);
}