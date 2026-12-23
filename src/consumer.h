/*
 * consumer.h - Tüketici iş parçacığı
 */
#ifndef CONSUMER_H
#define CONSUMER_H

/* pthread_create'e verilen giriş fonksiyonu; arg bir worker_t göstericisidir. */
void *consumer_main(void *arg);

#endif
