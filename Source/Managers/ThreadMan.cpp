#include "ThreadMan.h"

using namespace RTE;

ThreadMan::ThreadMan() {
	Clear();
	Create();
}

ThreadMan::~ThreadMan() {
	Destroy();
}

void ThreadMan::Clear() {
	m_PriorityThreadPool.reset();
	const unsigned int hardwareThreads = std::thread::hardware_concurrency();
	m_BackgroundThreadPool.reset(hardwareThreads > 2 ? hardwareThreads - 1 : (hardwareThreads > 0 ? hardwareThreads : 1));
}

int ThreadMan::Create() {
	return 0;
}

void ThreadMan::Destroy() {
	Clear();
}
