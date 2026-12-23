/*
 * producer.h - Üretici iş parçacığı
 */
#ifndef PRODUCER_H
#define PRODUCER_H

/* pthread_create'e verilen giriş fonksiyonu; arg bir worker_t göstericisidir. */
void *producer_main(void *arg);

#endif
