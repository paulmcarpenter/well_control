#include <iostream>
#include <iomanip>
#include <ctime>
#include <sstream>
#include "dst.h"

int main()
{
	const char *time = "2026-10-25 00:10";
	std::istringstream in(time); // put the date in an istringstream
    std::tm t{};
    in >> std::get_time(&t, "%Y-%m-%d %H:%M"); // extract it into a std::tm
    int timestamp = std::mktime(&t);   // get epoch

	std::cout << "time string " << time << std::endl;
	std::cout << "timestamp " << timestamp << std::endl;
	std::cout << "is_dst " <<  is_dst(timestamp) << std::endl;
}
